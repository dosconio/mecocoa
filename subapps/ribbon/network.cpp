#include "ribbon.hpp"
#include <stdio.h>
#include <stdlib.h>
#include "../../include/syscall.hpp"

static constexpr stduint kNetWidth = 248;
static constexpr stduint kNetHeight = 228;

static bool has_network_service = false;
static bool tray_any_link_up = false;
static bool tray_tx_active = false;
static bool tray_rx_active = false;
static uint32 last_tx_frames = 0;
static uint32 last_rx_frames = 0;
static bool stats_primed = false;

static syscall_net_interface_ipv4_t s_iface_buf;
static syscall_net_route_ipv4_t s_route_buf;
static syscall_net_stats_t s_stats_buf;

static Button btn_net_prev("<");
static Button btn_net_next(">");
static Button btn_net_dhcp("DHCP Renew");

void ApplyNetworkLango(Lango lang) {
	switch (lang) {
	case Lango_Japanese:
		btn_net_dhcp.text = "DHCP更新";
		break;
	case Lango_Chinese:
		btn_net_dhcp.text = "刷新租约";
		break;
	default:
		btn_net_dhcp.text = "DHCP Renew";
		break;
	}
}

bool HasNetworkService() {
	return has_network_service;
}

static bool QueryInterfaceCount(stduint& out_count) {
	out_count = 0;
#if (_ACCM & 0xFF00) == 0x8600
	stdsint rc = (stdsint)syscall(syscall_t::ROUT,
		stduint(syscall_net_route_func_t::IPv4InterfaceCount),
		_IMM(&out_count), sizeof(out_count));
	return rc >= 0;
#else
	return false;
#endif
}

static bool QueryInterfaceByIndex(stduint index, syscall_net_interface_ipv4_t& out_iface) {
	MemSet(&out_iface, 0, sizeof(out_iface));
#if (_ACCM & 0xFF00) == 0x8600
	out_iface.link_index = uint16(index);
	stdsint rc = (stdsint)syscall(syscall_t::ROUT,
		stduint(syscall_net_route_func_t::IPv4Interface),
		_IMM(&out_iface), sizeof(out_iface));
	return rc >= 0;
#else
	(void)index;
	return false;
#endif
}

static bool QueryDefaultRoute(syscall_net_route_ipv4_t& out_route) {
	MemSet(&out_route, 0, sizeof(out_route));
#if (_ACCM & 0xFF00) == 0x8600
	stdsint rc = (stdsint)syscall(syscall_t::ROUT,
		stduint(syscall_net_route_func_t::IPv4Default),
		_IMM(&out_route), sizeof(out_route));
	return rc >= 0;
#else
	return false;
#endif
}

static bool QueryNetStats(syscall_net_stats_t& out_stats) {
	MemSet(&out_stats, 0, sizeof(out_stats));
#if (_ACCM & 0xFF00) == 0x8600
	stdsint rc = (stdsint)syscall(syscall_t::ROUT,
		stduint(syscall_net_route_func_t::NetStats),
		_IMM(&out_stats), sizeof(out_stats));
	return rc >= 0;
#else
	return false;
#endif
}

static bool IsInterfaceUp(const syscall_net_interface_ipv4_t& iface) {
	return (iface.flags & syscall_net_route_flag_up) != 0 && iface.link_state != 0;
}

bool PollNetworkTrayState() {
	stduint count = 0;
	if (!QueryInterfaceCount(count)) {
		has_network_service = false;
		return false;
	}
	has_network_service = true;

	bool any_up = false;
	for (stduint i = 0; i < count; ++i) {
		if (QueryInterfaceByIndex(i, s_iface_buf) && IsInterfaceUp(s_iface_buf)) {
			any_up = true;
			break;
		}
	}

	bool tx_act = false;
	bool rx_act = false;
	if (QueryNetStats(s_stats_buf)) {
		if (stats_primed) {
			tx_act = (s_stats_buf.tx_frames != last_tx_frames);
			rx_act = (s_stats_buf.rx_frames != last_rx_frames);
		}
		last_tx_frames = s_stats_buf.tx_frames;
		last_rx_frames = s_stats_buf.rx_frames;
		stats_primed = true;
	}

	bool changed = (any_up != tray_any_link_up) ||
		(tx_act != tray_tx_active) ||
		(rx_act != tray_rx_active);
	tray_any_link_up = any_up;
	tray_tx_active = tx_act;
	tray_rx_active = rx_act;
	return changed;
}

void InitNetworkState() {
	has_network_service = false;
	tray_any_link_up = false;
	tray_tx_active = false;
	tray_rx_active = false;
	stats_primed = false;
	(void)PollNetworkTrayState();
	ApplyNetworkLango(current_lang);
}

// 16x16 inline color palette bitmap for dual-monitor network icon
// 'R' = back monitor screen (RX), 'T' = front monitor screen (TX)
static const char kNetDualMonitorBitmap[16][17] = {
	"................",
	".#########......",
	".#WWWWWWW#......",
	".#WRRRRRW#......",
	".#WRRRRRW#......",
	".#WRRRRRW######.",
	".#WWWWWWW#WWWW#.",
	".###GGG###TTTW#.",
	"..#####.#WTTTW#.",
	"........#WTTTW#.",
	"........#WWWW##.",
	"........###GG##.",
	".........#####..",
	"................",
	"................",
	"................",
};

// 16x16 wireless signal bars bitmap for wlan/wifi interfaces
static const char kNetWirelessBitmap[16][17] = {
	"................",
	"............###.",
	"............#T#.",
	"............#T#.",
	".........###.#T#",
	".........#T#.#T#",
	".........#T#.#T#",
	"......###.#T.#T#",
	"......#R#.#T.#T#",
	"......#R#.#T.#T#",
	"...###.#R.#T.#T#",
	"...#R#.#R.#T.#T#",
	"...#R#.#R.#T.#T#",
	"...###.###.##.##",
	"................",
	"................",
};

// 16x16 loopback icon for local interfaces
static const char kNetLoopbackBitmap[16][17] = {
	"................",
	"....########....",
	"...#TTTTTTTT#...",
	"..#TT######TT#..",
	"..#T#......#T#..",
	"..#T#.####.#T#..",
	"..#T#..###.#T#..",
	".......#........",
	"........#.......",
	"..#R#.###..#R#..",
	"..#R#.####.#R#..",
	"..#R#......#R#..",
	"..#RR######RR#..",
	"...#RRRRRRRR#...",
	"....########....",
	"................",
};

static const char kNetDownOverlay[6][7] = {
	"XX..XX",
	".XXXX.",
	"..XX..",
	"..XX..",
	".XXXX.",
	"XX..XX",
};

enum class NetIconKind {
	Wired,
	Wireless,
	Loopback,
};

static NetIconKind ClassifyInterfaceKind(rostr name) {
	if (!name || !*name) return NetIconKind::Wired;
	if ((name[0] == 'l' || name[0] == 'L') && (name[1] == 'o' || name[1] == 'O')) {
		return NetIconKind::Loopback;
	}
	if ((name[0] == 'w' || name[0] == 'W') &&
		(name[1] == 'l' || name[1] == 'L' || name[1] == 'i' || name[1] == 'I')) {
		return NetIconKind::Wireless;
	}
	return NetIconKind::Wired;
}

static void DrawNetworkIconInternal(Color* buffer, stduint pitch, stduint width, stduint height,
	stduint x, stduint y, NetIconKind kind, bool link_up, bool tx_lit, bool rx_lit)
{
	if (!buffer) return;
	const char (*bmap)[17] = kNetDualMonitorBitmap;
	if (kind == NetIconKind::Wireless) bmap = kNetWirelessBitmap;
	else if (kind == NetIconKind::Loopback) bmap = kNetLoopbackBitmap;

	Color rx_col = !link_up ? RColor(0xFF303030) : (rx_lit ? RColor(0xFF20E040) : RColor(0xFF104060));
	Color tx_col = !link_up ? RColor(0xFF303030) : (tx_lit ? RColor(0xFF20B8FF) : RColor(0xFF104060));

	for (stduint row = 0; row < 16; ++row) {
		if (y + row >= height) break;
		for (stduint col = 0; col < 16; ++col) {
			if (x + col >= width) break;
			char ch = bmap[row][col];
			Color c = 0;
			bool draw = true;
			switch (ch) {
			case '#': c = RColor(0xFF000000); break;
			case 'W': c = RColor(0xFFDFDFDF); break;
			case 'G': c = RColor(0xFF808080); break;
			case 'R': c = rx_col; break;
			case 'T': c = tx_col; break;
			default: draw = false; break;
			}
			if (draw) {
				buffer[(y + row) * pitch + (x + col)] = c;
			}
		}
	}

	if (!link_up) {
		for (stduint mr = 0; mr < 6; ++mr) {
			stduint py = y + 9 + mr;
			if (py >= height) break;
			for (stduint mc = 0; mc < 6; ++mc) {
				stduint px = x + 10 + mc;
				if (px >= width) break;
				if (kNetDownOverlay[mr][mc] == 'X') {
					buffer[py * pitch + px] = RColor(0xFFD81818);
				}
			}
		}
	}
}

void DrawNetworkTrayIcon(Color* buffer, stduint pitch, stduint width, stduint height, stduint x, stduint y) {
	DrawNetworkIconInternal(buffer, pitch, width, height, x, y,
		NetIconKind::Wired, tray_any_link_up, tray_tx_active, tray_rx_active);
}

static rostr GetStateLabelText() {
	if (current_lang == Lango_Japanese) return "状態";
	if (current_lang == Lango_Chinese) return "状态";
	return "State";
}

static rostr GetMaskLabelText() {
	if (current_lang == Lango_Japanese || current_lang == Lango_Chinese) return "掩码";
	return "Mask";
}

static rostr GetGateLabelText() {
	if (current_lang == Lango_Japanese || current_lang == Lango_Chinese) return "网关";
	return "Gate";
}

static rostr GetShortSourceName(uint16 source, uint16 dhcp_state) {
	if (source == syscall_net_config_source_dhcp_bound || dhcp_state == syscall_net_dhcp_state_bound) {
		return "DHCP";
	}
	if (source == syscall_net_config_source_dhcp_offered ||
		dhcp_state == syscall_net_dhcp_state_discovering ||
		dhcp_state == syscall_net_dhcp_state_requesting) {
		return "DHCP..";
	}
	if (source == syscall_net_config_source_temporary) {
		return "Temp";
	}
	return "Static";
}

static void FormatIPv4Str(const uint8 ip[4], char* out, stduint cap) {
	if (!mcca_net_format_ipv4(out, cap, ip)) {
		sprintf(out, "0.0.0.0");
	}
}

static void FormatMacStr(const uint8 mac[6], char* out) {
	sprintf(out, "%02X:%02X:%02X:%02X:%02X:%02X",
		(unsigned)mac[0], (unsigned)mac[1], (unsigned)mac[2],
		(unsigned)mac[3], (unsigned)mac[4], (unsigned)mac[5]);
}

static void DrawNetworkPopup(Color* buffer, stduint w, stduint h, stduint sel_idx, stduint if_count) {
	FillRect(buffer, w, w, h, 0, 0, w, h, RColor(0xFFC6C6C6));
	FillRect(buffer, w, w, h, 0, 0, w, 1, RColor(0xFFFFFFFF));
	FillRect(buffer, w, w, h, 0, 0, 1, h, RColor(0xFFFFFFFF));
	FillRect(buffer, w, w, h, w - 1, 0, 1, h, RColor(0xFF000000));
	FillRect(buffer, w, w, h, 0, h - 1, w, 1, RColor(0xFF000000));

	BufferSheet sheet(buffer, w, h);

	btn_net_prev.sheet_area = Rectangle(Point(8, 7), Size2(24, 22));
	btn_net_next.sheet_area = Rectangle(Point(w - 32, 7), Size2(24, 22));
	BlitButton(buffer, w, btn_net_prev);
	BlitButton(buffer, w, btn_net_next);

	bool has_if = (if_count > 0 && QueryInterfaceByIndex(sel_idx, s_iface_buf));
	bool has_def_route = QueryDefaultRoute(s_route_buf);
	bool is_def_if = has_if && has_def_route &&
		((s_route_buf.flags & syscall_net_route_flag_up) != 0) &&
		(s_route_buf.link_index == s_iface_buf.link_index);

	char line_buf[48] = {};
	if (has_if) {
		bool up = IsInterfaceUp(s_iface_buf);
		NetIconKind kind = ClassifyInterfaceKind(s_iface_buf.name);
		DrawNetworkIconInternal(buffer, w, w, h, 38, 10, kind, up, tray_tx_active, tray_rx_active);
		rostr dev_name = s_iface_buf.name[0] ? s_iface_buf.name : "eth";
		sprintf(line_buf, "if%u:%s (%u/%u)%s",
			(unsigned)sel_idx, dev_name,
			(unsigned)(sel_idx + 1), (unsigned)if_count,
			is_def_if ? "*" : "");
		DrawPopupText(sheet, 58, 10, line_buf, Color::Black);
	} else {
		DrawNetworkIconInternal(buffer, w, w, h, 38, 10, NetIconKind::Wired, false, false, false);
		DrawPopupText(sheet, 60, 10, "No Interface (0/0)", RColor(0xFF802020));
	}

	// Sunken details card
	constexpr stduint card_x = 8;
	constexpr stduint card_y = 34;
	constexpr stduint card_w = kNetWidth - 16;
	constexpr stduint card_h = 124;
	FillRect(buffer, w, w, h, card_x, card_y, card_w, card_h, Color::White);
	FillRect(buffer, w, w, h, card_x, card_y, card_w, 1, RColor(0xFF808080));
	FillRect(buffer, w, w, h, card_x, card_y, 1, card_h, RColor(0xFF808080));
	FillRect(buffer, w, w, h, card_x, card_y + card_h - 1, card_w, 1, RColor(0xFFFFFFFF));
	FillRect(buffer, w, w, h, card_x + card_w - 1, card_y, 1, card_h, RColor(0xFFFFFFFF));

	// Labels (ASCII drawn here; non-ASCII drawn in FlushNetworkPopup)
	DrawPopupText(sheet, 14, 38, GetStateLabelText(), RColor(0xFF404040));
	DrawPopupText(sheet, 14, 58, "IPv4", RColor(0xFF404040));
	DrawPopupText(sheet, 14, 78, GetMaskLabelText(), RColor(0xFF404040));
	DrawPopupText(sheet, 14, 98, GetGateLabelText(), RColor(0xFF404040));
	DrawPopupText(sheet, 14, 118, "DNS", RColor(0xFF404040));
	DrawPopupText(sheet, 14, 138, "MAC", RColor(0xFF404040));

	for (stduint row = 0; row < 6; ++row) {
		DrawPopupText(sheet, 54, 38 + (stdsint)(row * 20), ":", RColor(0xFF404040));
	}

	if (has_if) {
		bool up = IsInterfaceUp(s_iface_buf);
		sprintf(line_buf, "%s (%s, MTU %u)",
			up ? "UP" : "DOWN",
			GetShortSourceName(s_iface_buf.config_source, s_iface_buf.dhcp_state),
			(unsigned)s_iface_buf.mtu);
		DrawPopupText(sheet, 66, 38, line_buf, up ? RColor(0xFF107820) : RColor(0xFFB02020));

		FormatIPv4Str(s_iface_buf.address, line_buf, sizeof(line_buf));
		DrawPopupText(sheet, 66, 58, line_buf, Color::Black);

		FormatIPv4Str(s_iface_buf.netmask, line_buf, sizeof(line_buf));
		DrawPopupText(sheet, 66, 78, line_buf, Color::Black);

		FormatIPv4Str(s_iface_buf.gateway, line_buf, sizeof(line_buf));
		DrawPopupText(sheet, 66, 98, line_buf, Color::Black);

		FormatIPv4Str(s_iface_buf.dns, line_buf, sizeof(line_buf));
		DrawPopupText(sheet, 66, 118, line_buf, Color::Black);

		FormatMacStr(s_iface_buf.hardware, line_buf);
		DrawPopupText(sheet, 66, 138, line_buf, RColor(0xFF202060));
	} else {
		DrawPopupText(sheet, 66, 38, "DOWN", RColor(0xFFB02020));
	}

	// Bottom TX / RX packet counter strip
	(void)QueryNetStats(s_stats_buf);
	Color tx_led = tray_tx_active ? RColor(0xFF20B8FF) : RColor(0xFF506070);
	Color rx_led = tray_rx_active ? RColor(0xFF20E040) : RColor(0xFF506070);
	FillRect(buffer, w, w, h, 12, 169, 8, 8, Color::Black);
	FillRect(buffer, w, w, h, 13, 170, 6, 6, tx_led);
	sprintf(line_buf, "TX:%u", (unsigned)s_stats_buf.tx_frames);
	DrawPopupText(sheet, 24, 165, line_buf, Color::Black);

	FillRect(buffer, w, w, h, 130, 169, 8, 8, Color::Black);
	FillRect(buffer, w, w, h, 131, 170, 6, 6, rx_led);
	sprintf(line_buf, "RX:%u", (unsigned)s_stats_buf.rx_frames);
	DrawPopupText(sheet, 142, 165, line_buf, Color::Black);

	btn_net_dhcp.sheet_area = Rectangle(Point(8, 190), Size2(w - 16, 28));
	BlitButton(buffer, w, btn_net_dhcp);
}

static void FlushNetworkLabels(stdsint net_id) {
	FlushPopupTextIfNonAscii(net_id, 14, 38, GetStateLabelText(), RColor(0xFF404040));
	FlushPopupTextIfNonAscii(net_id, 14, 78, GetMaskLabelText(), RColor(0xFF404040));
	FlushPopupTextIfNonAscii(net_id, 14, 98, GetGateLabelText(), RColor(0xFF404040));
}

static void FlushNetworkPopup(stdsint net_id) {
	sys_update_form(net_id, nullptr);
	FlushNetworkLabels(net_id);
	DrawButtonTextIfNonAscii(net_id, btn_net_dhcp);
}

// Partial update for 500ms timer ticks: only refreshes top icon, value column and TX/RX counter strip
static void FlushNetworkLiveMetrics(stdsint net_id) {
	Rectangle icon_dirty(Point(38, 10), Size2(16, 16));
	Rectangle vals_dirty(Point(64, 36), Size2(kNetWidth - 74, 120));
	Rectangle stats_dirty(Point(8, 164), Size2(kNetWidth - 16, 20));
	sys_update_form(net_id, &icon_dirty);
	sys_update_form(net_id, &vals_dirty);
	sys_update_form(net_id, &stats_dirty);
}

static stduint PickInitialInterfaceIndex(stduint if_count) {
	if (if_count == 0) return 0;
	if (QueryDefaultRoute(s_route_buf) &&
		(s_route_buf.flags & syscall_net_route_flag_up) != 0 &&
		s_route_buf.link_index < if_count) {
		return s_route_buf.link_index;
	}
	for (stduint i = 0; i < if_count; ++i) {
		if (QueryInterfaceByIndex(i, s_iface_buf) && IsInterfaceUp(s_iface_buf)) {
			return i;
		}
	}
	return 0;
}

static stdsint CreateNetworkForm(Size2 screen, stduint anchor_x, Color** out_buffer,
	stduint& out_sel_idx, stduint& out_if_count)
{
	stduint form_height = kRibbonClientHeight;
	stduint px = anchor_x > kNetWidth / 2 ? anchor_x - kNetWidth / 2 : 0;
	if (screen.x > kNetWidth && px + kNetWidth > screen.x) {
		px = screen.x - kNetWidth;
	}
	stduint py = screen.y > form_height + kNetHeight ? screen.y - form_height - kNetHeight : 0;
	Rectangle rect{ Point(px, py), Size2(kNetWidth, kNetHeight) };

	stdsint form_id = sys_create_form(~_IMM0, &rect, GraphicFormStyle_Titleless | GraphicFormStyle_Dock);
	if (form_id < 0) return form_id;

	Color* buffer = (Color*)malloc(kNetWidth * kNetHeight * sizeof(Color));
	if (!buffer) {
		sys_close_form(form_id);
		return -1;
	}

	out_if_count = 0;
	(void)QueryInterfaceCount(out_if_count);
	out_sel_idx = PickInitialInterfaceIndex(out_if_count);

	btn_net_prev.pressed = false;
	btn_net_next.pressed = false;
	btn_net_dhcp.pressed = false;

	sys_set_form_buffer(form_id, buffer);
	DrawNetworkPopup(buffer, kNetWidth, kNetHeight, out_sel_idx, out_if_count);
	FlushNetworkPopup(form_id);
	sys_set_timer(form_id, 500);

	*out_buffer = buffer;
	return form_id;
}

bool RunNetworkPopup(Size2 screen, stduint anchor_x) {
	if (!has_network_service) return false;
	bool orig_up = tray_any_link_up;
	bool orig_tx = tray_tx_active;
	bool orig_rx = tray_rx_active;

	Color* net_buf = nullptr;
	stduint sel_idx = 0;
	stduint if_count = 0;
	stdsint net_id = CreateNetworkForm(screen, anchor_x, &net_buf, sel_idx, if_count);
	if (net_id < 0) return false;

	bool net_open = true;
	while (net_open) {
		SheetMessage nmsg;
		if (sys_fetch_msg(net_id, true, &nmsg)) {
			if (nmsg.event == SheetEvent::onLeave) {
				net_open = false;
				break;
			}
			if (nmsg.event == SheetEvent::onTimer) {
				(void)PollNetworkTrayState();
				stduint new_count = 0;
				(void)QueryInterfaceCount(new_count);
				bool count_changed = (new_count != if_count);
				if_count = new_count;
				if (if_count == 0) sel_idx = 0;
				else if (sel_idx >= if_count) sel_idx = if_count - 1;

				DrawNetworkPopup(net_buf, kNetWidth, kNetHeight, sel_idx, if_count);
				if (count_changed) {
					FlushNetworkPopup(net_id);
				} else {
					FlushNetworkLiveMetrics(net_id);
				}
			} else if (nmsg.event == SheetEvent::onClick || nmsg.event == SheetEvent::onMoved) {
				Point nrel(nmsg.args[0], nmsg.args[1]);
				stduint npara1 = nmsg.args[2];

				bool prev_was = btn_net_prev.pressed;
				if (btn_net_prev.sheet_area.ifContain(nrel)) {
					btn_net_prev.onrupt(nmsg.event, nrel - btn_net_prev.sheet_area.getVertex(), npara1);
				} else {
					btn_net_prev.onrupt(SheetEvent::onLeave, nrel, 1);
				}

				bool next_was = btn_net_next.pressed;
				if (btn_net_next.sheet_area.ifContain(nrel)) {
					btn_net_next.onrupt(nmsg.event, nrel - btn_net_next.sheet_area.getVertex(), npara1);
				} else {
					btn_net_next.onrupt(SheetEvent::onLeave, nrel, 1);
				}

				bool dhcp_was = btn_net_dhcp.pressed;
				if (btn_net_dhcp.sheet_area.ifContain(nrel)) {
					btn_net_dhcp.onrupt(nmsg.event, nrel - btn_net_dhcp.sheet_area.getVertex(), npara1);
				} else {
					btn_net_dhcp.onrupt(SheetEvent::onLeave, nrel, 1);
				}

				bool btn_state_changed = (prev_was != btn_net_prev.pressed ||
					next_was != btn_net_next.pressed ||
					dhcp_was != btn_net_dhcp.pressed);
				bool switched_if = false;

				if (prev_was && !btn_net_prev.pressed && nmsg.event == SheetEvent::onClick && btn_net_prev.sheet_area.ifContain(nrel)) {
					if (if_count > 1) {
						sel_idx = (sel_idx == 0) ? (if_count - 1) : (sel_idx - 1);
						switched_if = true;
					}
				} else if (next_was && !btn_net_next.pressed && nmsg.event == SheetEvent::onClick && btn_net_next.sheet_area.ifContain(nrel)) {
					if (if_count > 1) {
						sel_idx = (sel_idx + 1) % if_count;
						switched_if = true;
					}
				} else if (dhcp_was && !btn_net_dhcp.pressed && nmsg.event == SheetEvent::onClick && btn_net_dhcp.sheet_area.ifContain(nrel)) {
					#if (_ACCM & 0xFF00) == 0x8600
					(void)mcca_net_dhcp_renew();
					#endif
					(void)PollNetworkTrayState();
					switched_if = true;
				}

				if (btn_state_changed || switched_if) {
					DrawNetworkPopup(net_buf, kNetWidth, kNetHeight, sel_idx, if_count);
					FlushNetworkPopup(net_id);
				}
			}
		}
	}

	sys_close_form(net_id);
	free(net_buf);
	btn_net_prev.pressed = false;
	btn_net_next.pressed = false;
	btn_net_dhcp.pressed = false;
	return (tray_any_link_up != orig_up) || (tray_tx_active != orig_tx) || (tray_rx_active != orig_rx);
}
