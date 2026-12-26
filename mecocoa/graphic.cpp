// ASCII g++ TAB4 LF
// AllAuthor: @dosconio, @ArinaMgk
// ModuTitle: [Service] Graphic - Video, Mouse and GUI Operations
// Copyright: Dosconio Mecocoa, BSD 3-Clause License
#include "../include/mecocoa.hpp"

static void SafeLaymanUpdate(SheetTrait* sheet, const Rectangle& rect) {
	#if _GUI_ENABLE
	global_layman.Lock()->Update(sheet, rect);
	#endif
}

#include "../devdriv/audio/au-buzzer.hpp"
#include <c/driver/mouse.h>
#include <c/driver/keyboard.h>
#include "../include/console.hpp"
#include "../include/filesys.hpp"
#include "../depends/desktop.hpp"
#if defined(_MCU_STM32H7x) && !CONFIG_ENABLE_MMU
#include <cpp/Device/Cache>
#include <cpp/System/Render.hpp>
#endif

// #define _TEST_PCSpeaker

extern uni::VideoConsole2* global_vcon0;

#if !CONFIG_ENABLE_MMU
#define StrCopyP(a,b,c,d,e) StrCopyN(a,c,e)
#endif

#if _GUI_ENABLE

const int kMouseCursorWidth = 15;
const int kMouseCursorHeight = 24;
char mouse_cursor_shape[kMouseCursorHeight][kMouseCursorWidth + 1] = {
	"@              ",
	"@@             ",
	"@.@            ",
	"@..@           ",
	"@...@          ",
	"@....@         ",
	"@.....@        ",
	"@......@       ",
	"@.......@      ",
	"@........@     ",
	"@.........@    ",
	"@..........@   ",
	"@...........@  ",
	"@............@ ",
	"@......@@@@@@@@",
	"@.....@        ",
	"@....@         ",
	"@...@          ",
	"@..@           ",
	"@.@            ",
	"@@             ",
	"@              ",
	"               ",
	"               ",
};

char mouse_cursor_resize_v[kMouseCursorHeight][kMouseCursorWidth + 1] = {
	"@@@@@          ",
	"@      @       ",
	"@     @@@      ",
	"@    @.@.@     ",
	"@   @..@..@    ",
	"   @...@...@   ",
	"  @@@@@@@@@@@  ",
	"     @.@.@     ",
	"     @...@     ",
	"     @...@     ",
	"     @...@     ",
	"     @...@     ",
	"     @...@     ",
	"     @...@     ",
	"     @...@     ",
	"     @.@.@     ",
	"  @@@@@@@@@@@  ",
	"   @...@...@   ",
	"    @..@..@    ",
	"     @.@.@     ",
	"      @@@      ",
	"       @       ",
	"               ",
	"               ",
};

char mouse_cursor_resize_h[kMouseCursorHeight][kMouseCursorWidth + 1] = {
	"@@@@@          ",
	"@              ",
	"@              ",
	"@              ",
	"@              ",
	"               ",
	"     @   @     ",
	"    @@   @@    ",
	"   @.@   @.@   ",
	"  @..@@@@@..@  ",
	" @...........@ ",
	"@@@@@@@@@@@@@@@",
	" @...........@ ",
	"  @..@@@@@..@  ",
	"   @.@   @.@   ",
	"    @@   @@    ",
	"     @   @     ",
	"               ",
	"               ",
	"               ",
	"               ",
	"               ",
	"               ",
	"               ",
};

char mouse_cursor_resize_nwse[kMouseCursorHeight][kMouseCursorWidth + 1] = {
	"@              ",
	" @@@@@@        ",
	" @....@        ",
	" @.@@@         ",
	" @.@ @.@       ",
	" @@@  @.@      ",
	"       @.@     ",
	"       @.@     ",
	"        @.@    ",
	"        @.@    ",
	"       @.@ @@@ ",
	"       @.@ @.@ ",
	"        @@@ .@ ",
	"        @....@ ",
	"        @@@@@@ ",
	"               ",
	"               ",
	"               ",
	"               ",
	"               ",
	"               ",
	"               ",
	"               ",
	"               ",
};

char mouse_cursor_resize_nesw[kMouseCursorHeight][kMouseCursorWidth + 1] = {
	"@@@@@          ",
	"@       @@@@@@ ",
	"@       @....@ ",
	"@        @@@.@ ",
	"@      @.@ @.@ ",
	"      @.@  @@@ ",
	"     @.@       ",
	"     @.@       ",
	"    @.@        ",
	"    @.@        ",
	" @@@ @.@       ",
	" @.@ @.@       ",
	" @. @@@        ",
	" @....@        ",
	" @@@@@@        ",
	"               ",
	"               ",
	"               ",
	"               ",
	"               ",
	"               ",
	"               ",
	"               ",
	"               ",
};

void Cursor::doshow(void* _) {
	auto p = _ ? (Color*)_ : sheet_buffer;
	if (!p) return;
	const char (*shape)[kMouseCursorWidth + 1] = mouse_cursor_shape;
	switch (cur_type) {
	case uni::CursorType::ResizeV:
		shape = mouse_cursor_resize_v;
		break;
	case uni::CursorType::ResizeH:
		shape = mouse_cursor_resize_h;
		break;
	case uni::CursorType::ResizeNWSE:
		shape = mouse_cursor_resize_nwse;
		break;
	case uni::CursorType::ResizeNESW:
		shape = mouse_cursor_resize_nesw;
		break;
	default:
		shape = mouse_cursor_shape;
		break;
	}
	for0(dy, kMouseCursorHeight) for0(dx, kMouseCursorWidth) {
		if (shape[dy][dx] == '@') {
			*p++ = 0xFF000000;// Point(position.x + dx, position.y + dy)
		}
		else if (shape[dy][dx] == '.') {
			*p++ = 0x7FFFFFFF;
		}
		else {
			*p++ = 0x00FFFFFF;
		}
	}
}

void Cursor::setType(uni::CursorType type) {
	if (cur_type == type) return;
	cur_type = type;
	doshow(sheet_buffer);
	if (sheet_parent) sheet_parent->Update(this, Rectangle(Point(0, 0), sheet_area.getSize()));
}

void LayerManager2::setCursorType(uni::CursorType type) {
	if (Cursor::global_cursor) {
		Cursor::global_cursor->setType(type);
	}
}

void Cursor::setSheet(LayerManager& layman, const Point& vertex) {
	sheet_buffer = (Color*)mem.allocate(kMouseCursorWidth * kMouseCursorHeight * sizeof(Color));
	doshow(sheet_buffer);
	InitializeSheet(layman, vertex, { kMouseCursorWidth,kMouseCursorHeight }, sheet_buffer);
	layman.Append(this);
}

// Cursor mutation uses the same global_layman lock for all screen layers.
Point Cursor::GetScreenPosition() const {
	return display_layer_ ? display_layer_->window.getVertex() + sheet_area.getVertex() : sheet_area.getVertex();
}

void Cursor::MoveTo(const Point& position) {
	const auto screen = global_layman.unsafe_ptr()->window.getSize();
	if (!screen.x || !screen.y || !sheet_parent) return;
	const Point target(minof(position.x, screen.x - 1), minof(position.y, screen.y - 1));
	if (display_layer_) {
		if (display_layer_->Place) display_layer_->Place(*display_layer_, target - sheet_area.getVertex());
	}
	else {
		const auto current = sheet_area.getVertex();
		sheet_parent->Domove(this, { stdsint(target.x) - stdsint(current.x), stdsint(target.y) - stdsint(current.y) });
	}
}

void Cursor::MoveBy(stdsint dx, stdsint dy) {
	const auto current = GetScreenPosition();
	const auto screen = global_layman.unsafe_ptr()->window.getSize();
	if (!screen.x || !screen.y) return;
	const stdsint current_x = stdsint(current.x), current_y = stdsint(current.y);
	const stdsint bounded_x = maxof(-current_x, minof(stdsint(screen.x - 1) - current_x, dx));
	const stdsint bounded_y = maxof(-current_y, minof(stdsint(screen.y - 1) - current_y, dy));
	MoveTo(Point(stduint(current_x + bounded_x), stduint(current_y + bounded_y)));
}

bool Cursor::MoveToLayer(GraphicLayer* layer) {
	if (layer == display_layer_) return true;
	if (!sheet_buffer || !sheet_parent) return false;
	if (layer && (!layer->manager || !layer->surface || !layer->Place || !layer->Disable ||
		layer->screen != Consman::current_video_device || layer->manager->subf ||
		sheet_area.width > layer->manager->window.width || sheet_area.height > layer->manager->window.height)) return false;
	const Point position = GetScreenPosition();
	const Rectangle old_area = sheet_area;
	auto* previous = sheet_parent;
	if (display_layer_ && display_layer_->Disable) display_layer_->Disable(*display_layer_);
	if (!previous->Remove(this)) return false;
	display_layer_ = layer;
	auto* target = layer ? layer->manager : global_layman.unsafe_ptr();
	InitializeSheet(*target, layer ? Point(0, 0) : position, old_area.getSize(), sheet_buffer);
	target->Append(this);
	pixel_writer_ = &target->getVCI();
	if (!layer) target->RaiseSheet(this);
	previous->Update(nullptr, old_area);
	target->Update(this, Rectangle(Point(0, 0), sheet_area.getSize()));
	if (layer && !layer->Place(*layer, position)) {
		MoveToLayer(nullptr);
		MoveTo(position);
		return false;
	}
	return true;
}

SheetTrait* LayerManager2::FindInputSheet(const Point& position) {
	for (auto* node = subf; node; node = node->next) {
		auto* sheet = static_cast<SheetTrait*>(node->offs);
		if (sheet && sheet != Cursor::global_cursor && sheet->sheet_area.ifContain(position)) return sheet;
	}
	return nullptr;
}

bool LayerManager2::RaiseSheet(SheetTrait* sheet) {
	if (!sheet || sheet == global_desktop || sheet->refSheetParent() != this) return false;
	auto* node = &sheet->refSheetNode();
	auto* anchor = subf && subf->offs == Cursor::global_cursor && sheet != Cursor::global_cursor ? subf : nullptr;
	if (node == (anchor ? anchor->next : subf)) return false;
	if (node->left) node->left->next = node->next;
	else subf = node->next;
	if (node->next) node->next->left = node->left;
	else subl = node->left;
	node->left = anchor;
	node->next = anchor ? anchor->next : subf;
	if (node->next) node->next->left = node;
	else subl = node;
	if (anchor) anchor->next = node;
	else subf = node;
	return true;
}

static void ClampSheetToWindow(SheetTrait* sheet, const Rectangle& window) {
	if (!sheet) return;
	stdsint max_x = maxof(0, (stdsint)window.width - (stdsint)minof((stduint)sheet->sheet_area.width, (stduint)window.width));
	stdsint max_y = maxof(0, (stdsint)window.height - (stdsint)minof((stduint)sheet->sheet_area.height, (stduint)window.height));
	if ((stdsint)sheet->sheet_area.x < 0) sheet->sheet_area.x = 0;
	if ((stdsint)sheet->sheet_area.y < 0) sheet->sheet_area.y = 0;
	if ((stdsint)sheet->sheet_area.x > max_x) sheet->sheet_area.x = max_x;
	if ((stdsint)sheet->sheet_area.y > max_y) sheet->sheet_area.y = max_y;
}

bool Consman::AdoptVideoDevice(VideoDevice* dev) {
	if (!dev) return false;
	if (Cursor::global_cursor && Cursor::global_cursor->GetDisplayLayer()) {
		auto layman = global_layman.Lock();
		if (!Cursor::global_cursor->MoveToLayer(nullptr)) return false;
	}
	Rectangle screen_rect(Point(0, 0), dev->GetFramebuffer().screen_size, Color::Black);
	bool has_runtime_gui = false;
	{
		auto layman = global_layman.Lock();
		has_runtime_gui = (global_vcon0 != nullptr) || (Cursor::global_cursor != nullptr) || (layman->subf != nullptr);
		layman->Reset(dev, screen_rect);
		layman->sheet_area = screen_rect;
		layman->video_memory = dev->GetFramebuffer().physical_range.address;
		layman->pixel_fmt = dev->GetFramebuffer().format;
	}
	Consman::current_video_device = dev;

	// Early boot only needs to bind the new device into the layman.
	// Full redraw/reconfigure must wait until framebuffer mapping and GUI roots exist.
	if (!has_runtime_gui) {
		return true;
	}
	#if _GUI_DOUBLE_BUFFER
	if (Consman::enable_dubuffer) {
		Consman::enable_2buffer();
	}
	#endif

	{
		auto layman = global_layman.Lock();
		Cursor::moving_sheet = nullptr;
		if (Cursor::global_cursor) {
			Cursor::global_cursor->pixel_writer_ = &layman->getVCI();
		}
		if (global_vcon0) {
			global_vcon0->Reconfigure(&layman->getVCI(), *layman, screen_rect);
		}
		if (global_desktop) {
			global_desktop->Reconfigure(*layman, screen_rect);
		}
		for (auto crt = layman->subf; crt; crt = crt->next) {
			auto* sheet = (SheetTrait*)crt->offs;
			ClampSheetToWindow(sheet, layman->window);
		}
		layman->dirty_area = screen_rect;
		layman->is_dirty = true;
		layman->UpdateForce(nullptr, layman->window);
	}
	return true;
}

class PublishedVideoProxy : public VideoDevice {
public:
	FramebufferInfo fb_info;
	uni::ScreenBridge renderer;
	stduint owner_pid = 0;
	stduint owner_tid = 0;
	stduint dev_handle = 0;
	uint32 caps = 0;
	const char* driver_name = nullptr;

	PublishedVideoProxy() : renderer(fb_info) {}

	virtual const FramebufferInfo& GetFramebuffer() const override { return fb_info; }
	virtual bool setMode(const VideoMode& mode) override {
		if (!owner_tid || !(caps & GraphicDriverCap_SetMode)) return false;
		stduint args[4] = {
			(stduint)mode.resolution.x,
			(stduint)mode.resolution.y,
			(stduint)mode.format,
			0
		};
		return syssend_async(owner_tid, args, byteof(args), _IMM(GraphicMsg::DRV_SETMODE)) == 0;
	}
	virtual void Flush(const Rectangle& rect) override {
		(void)rect;
	}
	virtual void SetCursor(const Point& disp) const override { renderer.SetCursor(disp); }
	virtual Point GetCursor() const override { return renderer.GetCursor(); }
	virtual void DrawPoint(const Point& disp, Color color) const override { renderer.DrawPoint(disp, color); }
	virtual void DrawRectangle(const Rectangle& rect) const override { renderer.DrawRectangle(rect); }
	virtual void DrawFont(const Point& disp, const DisplayFont& font, const String& str) const override { renderer.DrawFont(disp, font, str); }
	virtual Color GetColor(Point p) const override { return renderer.GetColor(p); }
	virtual void DrawPoints(const Rectangle& rect, const Color* base) const override { renderer.DrawPoints(rect, base); }
};

#if (_MCCA & 0xFF00) == 0x8600
// The published framebuffer protocol and its PCI aperture are x86-only
static PublishedVideoProxy* published_video_proxy = nullptr;

static stduint PublishedVideoBpp(uni::PixelFormat format, uint32 width, uint32 pitch) {
	switch (format) {
	case uni::PixelFormat::ARGB8888:
	case uni::PixelFormat::ABGR8888:
	case uni::PixelFormat::RGBA8888:
	case uni::PixelFormat::BGRA8888:
		return 32;
	case uni::PixelFormat::RGB565:
	case uni::PixelFormat::BGR565:
	case uni::PixelFormat::ARGB1555:
	case uni::PixelFormat::ARGB4444:
		return 16;
	case uni::PixelFormat::RGB888:
		return 24;
	default:
		return width ? (pitch * 8 / width) : 0;
	}
}

bool PwcallValidateDeviceResourceRange(ProcessBlock* pb, stduint dev_handle, uint32 resource_type, uint32 resource_index, uint64 start, uint64 length);

static stdsint GraphicMsg_DRV_ATTACH(FMT_GraphicMsg_DRV_ATTACH* usr_info, ProcessBlock* pb, stduint sig_src) {
	if (!usr_info || !pb) return -1;
	FMT_GraphicMsg_DRV_ATTACH info{};
	MccaMemCopyP(&info, nullptr, true, usr_info, pb, false, sizeof(info));
	if (info.version != GraphicDriverProtocolVersion) return -1;
	if (info.resource_type != _IMM(DeviceResourceType::PciBarMmio)) return -1;
	if (!info.dev_handle || !info.fb_length || !info.width || !info.height || !info.pitch) return -1;

	const uint64 physical64 = info.fb_start + info.fb_offset;
	if (physical64 < info.fb_start) return -1;
	if ((uint64)(stduint)physical64 != physical64) return -1;
	if ((uint64)(stduint)info.fb_length != info.fb_length) return -1;
	if (!PwcallValidateDeviceResourceRange(
		pb,
		info.dev_handle,
		info.resource_type,
		info.resource_index,
		physical64,
		info.fb_length)) {
		return -1;
	}
	const stduint physical = (stduint)physical64;
	#if CONFIG_ENABLE_MMU
	if (!Memory::MapFramebufferPages(physical, (stduint)info.fb_length)) return -1;
	#endif

	if (!published_video_proxy) {
		published_video_proxy = new PublishedVideoProxy();
		if (!published_video_proxy) return -1;
	}
	auto* proxy = published_video_proxy;
	proxy->owner_pid = pb->pid;
	proxy->owner_tid = sig_src;
	proxy->dev_handle = info.dev_handle;
	proxy->caps = info.caps;
	proxy->driver_name = nullptr;
	stduint device_owner_pid = 0;
	if (auto* node = Powercall::ResolveOwnedDeviceHandle(sig_src, info.dev_handle, &device_owner_pid)) {
		if (device_owner_pid == pb->pid) proxy->driver_name = node->fields.binding.driver_name;
	}
	proxy->fb_info.physical_range = Slice{ physical, (stduint)info.fb_length };
	proxy->fb_info.screen_size = Size2(info.width, info.height);
	proxy->fb_info.pitch = info.pitch;
	proxy->fb_info.format = uni::PixelFormat(info.format);
	proxy->fb_info.bpp = PublishedVideoBpp(proxy->fb_info.format, info.width, info.pitch);

	return Consman::AdoptVideoDevice(proxy) ? 0 : -1;
}
#endif

const char* Consman::GetPublishedVideoDriverName(const VideoDevice* dev) {
	#if (_MCCA & 0xFF00) == 0x8600
	return dev && dev == published_video_proxy ? published_video_proxy->driver_name : nullptr;
	#else
	(void)dev;
	return nullptr;
	#endif
}

// hand_mouse - runs only in Graphic thread, no lock needed
void HandlePointerMessage(MouseGeneralMessage mmsg) {
	const stdsint movement_x = mmsg.movement.x;
	const stdsint movement_y = mmsg.movement.y;
	byte change_btns = 0;// 0RML0RML
	if (Cursor::mouse_btnl_dn != mmsg.btn_left) change_btns |= 0b001;
	if (Cursor::mouse_btnm_dn != mmsg.btn_middle) change_btns |= 0b010;
	if (Cursor::mouse_btnr_dn != mmsg.btn_right) change_btns |= 0b100;
	if (mmsg.btn_left) change_btns |= 0b00010000;
	if (mmsg.btn_middle) change_btns |= 0b00100000;
	if (mmsg.btn_right) change_btns |= 0b01000000;

	if ((change_btns & 0b1) && !mmsg.btn_left) {
		Cursor::moving_sheet = nullptr;
		// Shape of Cursor
		if (Cursor::resizing_sheet) {
			SheetTrait* r_sheet = Cursor::resizing_sheet;
			Rectangle old_ghost = Cursor::ghost_rect;
			Rectangle final_rect = Cursor::ghost_rect;
			Cursor::resizing_sheet = nullptr;
			Cursor::ghost_rect = Rectangle();

			SafeLaymanUpdate(nullptr, old_ghost);

			::uni::Witch::Form* pfrm = static_cast<::uni::Witch::Form*>(r_sheet);
			if (pfrm) {
				Rectangle old_rect = pfrm->sheet_area;
				if (final_rect.width != old_rect.width || final_rect.height != old_rect.height ||
					final_rect.x != old_rect.x || final_rect.y != old_rect.y) {
					Color* new_buf = new Color[final_rect.getArea()];
					if (new_buf) {
						if (pfrm->sheet_buffer) delete[] pfrm->sheet_buffer;
						pfrm->Resize(final_rect, new_buf);
						pfrm->normal_rect = final_rect;
					}
					SheetMessage smsg;
					smsg.event = SheetEvent::onResize;
					smsg.args[0] = final_rect.width;
					smsg.args[1] = final_rect.height;
					smsg.args[2] = old_rect.width;
					smsg.args[3] = old_rect.height;
					pfrm->PushMessage(smsg);

					SafeLaymanUpdate(nullptr, old_rect);
					SafeLaymanUpdate(pfrm, final_rect);
					Consman::SwitchForm(pfrm);
				}
			}
			if (Cursor::global_cursor) {
				Cursor::global_cursor->setType(uni::CursorType::Normal);
			}
		}
	}

	Cursor::mouse_btnl_dn = mmsg.btn_left;
	Cursor::mouse_btnm_dn = mmsg.btn_middle;
	Cursor::mouse_btnr_dn = mmsg.btn_right;

	// for paint app
	const bool cursor_moved_before_click = (change_btns & 0b1) && !mmsg.btn_left && (movement_x || movement_y);
	if (cursor_moved_before_click) {
		// A release packet can also carry the final stroke displacement.
		auto layman = global_layman.Lock();
		Cursor::global_cursor->MoveBy(movement_x, movement_y);
	}
	Point cursor_p = Cursor::global_cursor->GetScreenPosition();

	// Handle Clicks and Z-order
	SheetTrait* sheet = nullptr;
	bool needs_update = false;
	SheetTrait* leave_sheet = nullptr;
	SheetTrait* click_sheet = nullptr;
	Point click_rel_p;

	{
		auto layman = global_layman.Lock();
		if ((change_btns & 0b111) && (sheet = layman->FindInputSheet(cursor_p))) {
			click_rel_p = cursor_p - sheet->sheet_area.getVertex();
			if (Consman::last_click_sheet && Consman::last_click_sheet != sheet) {
				leave_sheet = Consman::last_click_sheet;
			}
			click_sheet = sheet;
			Consman::last_click_sheet = sheet;

			needs_update = layman->RaiseSheet(sheet);
		}
	}
	
	if (leave_sheet) {
		leave_sheet->onrupt(SheetEvent::onLeave, Point(0, 0), 1);
	}
	if (click_sheet) {
		click_sheet->onrupt(SheetEvent::onClick, click_rel_p, change_btns);
	}
	
	if (needs_update) {
		SafeLaymanUpdate(nullptr, sheet->sheet_area);
	}

	// Handle Movement
	if (movement_x || movement_y) {
		{
			auto layman = global_layman.Lock();
			if (!cursor_moved_before_click) Cursor::global_cursor->MoveBy(movement_x, movement_y);
			if (Cursor::moving_sheet) {
				const auto current = Cursor::moving_sheet->sheet_area.getVertex();
				const stdsint x = stdsint(current.x), y = stdsint(current.y);
				const stdsint dx = maxof(-x, minof(stdsint(layman->window.width - 1) - x, movement_x));
				const stdsint dy = maxof(-y, minof(stdsint(layman->window.height - 1) - y, movement_y));
				layman->Domove(Cursor::moving_sheet, { dx, dy });
			}
		}
		// Shape of Cursor
		if (Cursor::resizing_sheet) {
			Point current_cursor_p = Cursor::global_cursor->GetScreenPosition();
			stdsint delta_x = current_cursor_p.x - Cursor::resize_start_cursor.x;
			stdsint delta_y = current_cursor_p.y - Cursor::resize_start_cursor.y;
			Rectangle old_ghost = Cursor::ghost_rect;
			Rectangle new_ghost = Cursor::resize_start_rect;

			const stdsint min_w = 120;
			const stdsint min_h = 60;

			switch (Cursor::resize_hit_mode) {
			case uni::Witch::FormHitTest::BorderLeft:
				if ((stdsint)new_ghost.width - delta_x >= min_w) {
					new_ghost.x += delta_x;
					new_ghost.width -= delta_x;
				} else {
					new_ghost.x += ((stdsint)new_ghost.width - min_w);
					new_ghost.width = min_w;
				}
				break;
			case uni::Witch::FormHitTest::BorderRight:
				if ((stdsint)new_ghost.width + delta_x >= min_w) {
					new_ghost.width += delta_x;
				} else {
					new_ghost.width = min_w;
				}
				break;
			case uni::Witch::FormHitTest::BorderTop:
				if ((stdsint)new_ghost.height - delta_y >= min_h) {
					new_ghost.y += delta_y;
					new_ghost.height -= delta_y;
				} else {
					new_ghost.y += ((stdsint)new_ghost.height - min_h);
					new_ghost.height = min_h;
				}
				break;
			case uni::Witch::FormHitTest::BorderBottom:
				if ((stdsint)new_ghost.height + delta_y >= min_h) {
					new_ghost.height += delta_y;
				} else {
					new_ghost.height = min_h;
				}
				break;
			case uni::Witch::FormHitTest::CornerTopLeft:
				if ((stdsint)new_ghost.width - delta_x >= min_w) {
					new_ghost.x += delta_x;
					new_ghost.width -= delta_x;
				} else {
					new_ghost.x += ((stdsint)new_ghost.width - min_w);
					new_ghost.width = min_w;
				}
				if ((stdsint)new_ghost.height - delta_y >= min_h) {
					new_ghost.y += delta_y;
					new_ghost.height -= delta_y;
				} else {
					new_ghost.y += ((stdsint)new_ghost.height - min_h);
					new_ghost.height = min_h;
				}
				break;
			case uni::Witch::FormHitTest::CornerTopRight:
				if ((stdsint)new_ghost.width + delta_x >= min_w) {
					new_ghost.width += delta_x;
				} else {
					new_ghost.width = min_w;
				}
				if ((stdsint)new_ghost.height - delta_y >= min_h) {
					new_ghost.y += delta_y;
					new_ghost.height -= delta_y;
				} else {
					new_ghost.y += ((stdsint)new_ghost.height - min_h);
					new_ghost.height = min_h;
				}
				break;
			case uni::Witch::FormHitTest::CornerBottomLeft:
				if ((stdsint)new_ghost.width - delta_x >= min_w) {
					new_ghost.x += delta_x;
					new_ghost.width -= delta_x;
				} else {
					new_ghost.x += ((stdsint)new_ghost.width - min_w);
					new_ghost.width = min_w;
				}
				if ((stdsint)new_ghost.height + delta_y >= min_h) {
					new_ghost.height += delta_y;
				} else {
					new_ghost.height = min_h;
				}
				break;
			case uni::Witch::FormHitTest::CornerBottomRight:
				if ((stdsint)new_ghost.width + delta_x >= min_w) {
					new_ghost.width += delta_x;
				} else {
					new_ghost.width = min_w;
				}
				if ((stdsint)new_ghost.height + delta_y >= min_h) {
					new_ghost.height += delta_y;
				} else {
					new_ghost.height = min_h;
				}
				break;
			default:
				break;
			}

			if (new_ghost.x != old_ghost.x || new_ghost.y != old_ghost.y ||
				new_ghost.width != old_ghost.width || new_ghost.height != old_ghost.height) {
				Cursor::ghost_rect = new_ghost;
				SafeLaymanUpdate(nullptr, old_ghost);
				SafeLaymanUpdate(nullptr, new_ghost);
			}
		}

		static uint64 last_onmoved_tick = 0;

		//{} Parameter in kconfig
		constexpr uint64 mouse_move_interval_ticks = (20u * CONFIG_SysTickFreq + 999u) / 1000u;

		if (!Cursor::resizing_sheet && ((change_btns & 0b111) || (tick - last_onmoved_tick >= mouse_move_interval_ticks))) {
			Point current_cursor_p = Cursor::global_cursor->GetScreenPosition();
			SheetTrait* hover_sheet = global_layman.Lock()->FindInputSheet(current_cursor_p);
			if (hover_sheet) {
				Point rel_p = current_cursor_p - hover_sheet->sheet_area.getVertex();
				hover_sheet->onrupt(SheetEvent::onMoved, rel_p, change_btns);
			}
			last_onmoved_tick = tick;
		}
	}
}

void hand_mouse(MouseGeneralMessage mmsg) {
	HandlePointerMessage(mmsg);
}

namespace {
	constexpr stduint MouseInputSourceLimit = 16u;

	struct MouseInputSourceState {
		const void* source;
		byte buttons;
	};

	MouseInputSourceState mouse_input_sources[MouseInputSourceLimit]{};
	byte USB_mouse_source;
}

// Pointer callbacks enqueue to message_queue_conv so the Graphic thread owns GUI state.
// Per-source button state prevents one pointer device from releasing another device's buttons.
void hand_mouse_from_device(MouseGeneralMessage mmsg, const void* source) {
	if (!Consman::ento_gui) return; // No GUI: mouse events are meaningless
	SysMessage msg;
	msg.type = SysMessage::RUPT_MOUSE;
	auto queue = message_queue_conv.Lock();
	MouseInputSourceState* state = nullptr;
	MouseInputSourceState* free_state = nullptr;
	for0(index, MouseInputSourceLimit) {
		if (mouse_input_sources[index].source == source) {
			state = &mouse_input_sources[index];
			break;
		}
		if (!mouse_input_sources[index].source && !free_state) free_state = &mouse_input_sources[index];
	}
	if (!state) {
		state = free_state;
		if (state) state->source = source;
	}
	if (state) state->buttons = byte((mmsg.btn_left ? 1u : 0u) | (mmsg.btn_right ? 2u : 0u) | (mmsg.btn_middle ? 4u : 0u));
	byte buttons = 0;
	for0(index, MouseInputSourceLimit) buttons |= mouse_input_sources[index].buttons;
	mmsg.btn_left = (buttons & 1u) != 0;
	mmsg.btn_right = (buttons & 2u) != 0;
	mmsg.btn_middle = (buttons & 4u) != 0;
	msg.args.mou_event = mmsg;
	queue->Enqueue(msg);
}

void hand_mouse_usb(MouseGeneralMessage mmsg) {
	hand_mouse_from_device(mmsg, &USB_mouse_source);
}

void LayerManager::Dorupt(SheetTrait* who, SheetEvent event, Point rel_p, para_list args) {
	if (event == SheetEvent::onClick) {
		byte state = para_next(args, stduint);
		if ((state & 0b10001) == 0b10001) {
			// Shape of Cursor
			::uni::Witch::Form* pfrm = static_cast<::uni::Witch::Form*>(who);
			if (pfrm) {
				uni::Witch::FormHitTest hit = pfrm->HitTest(rel_p);
				if (hit >= uni::Witch::FormHitTest::BorderTop && hit <= uni::Witch::FormHitTest::CornerBottomRight) {
					Cursor::moving_sheet = nullptr;
					Cursor::resizing_sheet = who;
					Cursor::resize_hit_mode = hit;
					Cursor::resize_start_cursor = Cursor::global_cursor ? Cursor::global_cursor->GetScreenPosition() : Point();
					Cursor::resize_start_rect = who->sheet_area;
					Cursor::ghost_rect = who->sheet_area;
					SafeLaymanUpdate(nullptr, Cursor::ghost_rect);
					return;
				}
			}
			Cursor::moving_sheet = who;
			Cursor::resizing_sheet = nullptr;
		}
	}
}

// LayerManager2::Update - runs only in Graphic thread, no lock needed
void LayerManager2::Update(SheetTrait* who, const Rectangle& rect) {
	Rectangle abs_rect = who ? who->sheet_area : window;
	abs_rect.x += rect.x;
	abs_rect.y += rect.y;
	Rectangle dirty_rect(Point(abs_rect.x, abs_rect.y), Size2(rect.width, rect.height));

	this->AddDirty(dirty_rect);
	if (!lazy_update) UpdateForce(who, rect);
}

void LayerManager2::UpdateForce(SheetTrait* who, const Rectangle& rect) {
	if (!this) return;
	// Local VCI for blending into the sheet_buffer (back-buffer)
	VideoControlInterfaceMARGB8888 vcim(sheet_buffer, window.getSize());
	Rectangle abs_rect = who ? who->sheet_area : window;
	abs_rect.x += rect.x;
	abs_rect.y += rect.y;
	// Iterate through the rectangle and composite layers
	for0(i, rect.height) {
		Point point(abs_rect.x + 0, abs_rect.y + i);
		if (point.y >= window.height) break;
		for0(j, rect.width) {
			if (point.x >= window.width) break;
			if (sheet_buffer) {
				vcim.DrawPoint(point, EvaluateColor(point));
			}
			else if (pvci) pvci->DrawPoint(point, EvaluateColor(point));
			point.x++;
		}
	}
	// Shape of Cursor
	if (Cursor::resizing_sheet && Cursor::ghost_rect.getArea() > 0) {
		Rectangle gr = Cursor::ghost_rect;
		stdsint x1 = gr.x;
		stdsint y1 = gr.y;
		stdsint x2 = gr.x + (stdsint)gr.width - 1;
		stdsint y2 = gr.y + (stdsint)gr.height - 1;

		auto draw_dashed_pixel = [&](Point p) {
			if (p.x >= abs_rect.x && p.x < abs_rect.x + (stdsint)rect.width &&
				p.y >= abs_rect.y && p.y < abs_rect.y + (stdsint)rect.height &&
				(stdsint)p.x >= 0 && (stdsint)p.x < (stdsint)window.width &&
				(stdsint)p.y >= 0 && (stdsint)p.y < (stdsint)window.height) {
				Color c = (((p.x + p.y) / 4) % 2 == 0) ? Color::Black : Color::White;
				if (sheet_buffer) vcim.DrawPoint(p, c);
				else if (pvci) pvci->DrawPoint(p, c);
			}
		};

		for (stdsint x = x1; x <= x2; ++x) {
			draw_dashed_pixel(Point(x, y1));
			draw_dashed_pixel(Point(x, y2));
		}
		for (stdsint y = y1; y <= y2; ++y) {
			draw_dashed_pixel(Point(x1, y));
			draw_dashed_pixel(Point(x2, y));
		}
	}
	// Propagate to parent if exists
	if (sheet_parent) {
		sheet_parent->Update(this, Rectangle(
			Point(abs_rect.x, abs_rect.y),
			Size2(rect.width, rect.height)
		));
	}
	else if (!sheet_buffer && Consman::current_video_device) {
		Consman::current_video_device->Flush(abs_rect);
	}
}

#endif

// ---- ---- ---- ---- . ---- ---- ---- ----

volatile bool has_pending_timer = false;

extern void sysmsg_kbd(keyboard_event_t kbd_event);

struct GuiCleanupJob {
	stduint pid = 0;
	uni::Vector<SheetTrait*> forms;
};

static GuiCleanupJob* _BUF_PendingGuiCleanupJobs[32];
static SpinlockBlock<uni::Queue<GuiCleanupJob*>> pending_gui_cleanup_jobs(
	_BUF_PendingGuiCleanupJobs,
	numsof(_BUF_PendingGuiCleanupJobs));

static bool PopGuiCleanupJob(GuiCleanupJob*& out_job) {
	out_job = nullptr;
	return pending_gui_cleanup_jobs.Lock()->Dequeue(out_job);
}


// ---- ---- GUI Operation Helpers (Graphic thread only) ---- ----

#if _GUI_ENABLE
extern Mutex console_waiters_mutex;

// Teardown paths use the current sheet-parent chain to check whether a
// graf-side input reference still points into the subtree being destroyed.
static bool IsSheetInSubtreeOrSelf(SheetTrait* target, SheetTrait* root) {
	SheetTrait* curr = target;
	while (curr) {
		if (curr == root) return true;
		curr = (SheetTrait*)curr->refSheetParent();
	}
	return false;
}

// Detach and clean up all child layers under the specified root layer manager.
static void DetachLayerChildren(LayerManager* root) {
	if (!root) return;
	for (auto child = root->subf; child; child = child->next) {
		if (!child->offs) continue;
		auto sheet = cast<SheetTrait*>(child->offs);
		sheet->refSheetParent() = nullptr;
		global_layman.Lock()->UnregisterTimer(sheet);
	}
	root->subf = nullptr;
	root->subl = nullptr;
}

// Clear global TTY references to a vtty node after its GUI subtree has been detached.
// Must NOT hold scheduler_lock while acquiring focus_tty's Mutex, because
// Mutex::Acquire may sleep, and sleeping with a spinlock held deadlocks SMP.
static void CleanupTTYReferences(Dnode* nod) {
	if (!nod) return;
	// Collect PIDs under scheduler_lock (short hold, no allocation)
	constexpr stduint MAX_PROCS = 128;
	stduint pids[MAX_PROCS];
	stduint count = 0;
	{
		extern Spinlock scheduler_lock;
		SpinlockLocal guard(&scheduler_lock);
		for (auto pnod = Taskman::chain.Root(); pnod && count < MAX_PROCS; pnod = pnod->next) {
			auto p = cast<ProcessBlock*>(pnod->offs);
			pids[count++] = p->pid;
		}
	}
	// Clear focus_tty references outside scheduler_lock
	for (stduint i = 0; i < count; i++) {
		ProcessBlock* pb = ProcessBlock::AcquireActiveByPID(pids[i]);
		if (!pb) continue;
		auto focus_tty = pb->focus_tty.Lock();
		if (*focus_tty == nod) *focus_tty = nullptr;
		ProcessBlock::Release(pb);
	}
}

// Clear any pforms slot that still points at a detached Form.
// Same rationale as CleanupTTYReferences: no Mutex acquisition under spinlock.
static void CleanupFormReferences(::uni::Witch::Form* pfrm) {
	if (!pfrm) return;
	constexpr stduint MAX_PROCS = 128;
	stduint pids[MAX_PROCS];
	stduint count = 0;
	{
		extern Spinlock scheduler_lock;
		SpinlockLocal guard(&scheduler_lock);
		for (auto pnod = Taskman::chain.Root(); pnod && count < MAX_PROCS; pnod = pnod->next) {
			auto p = cast<ProcessBlock*>(pnod->offs);
			pids[count++] = p->pid;
		}
	}
	for (stduint i = 0; i < count; i++) {
		ProcessBlock* pb = ProcessBlock::AcquireActiveByPID(pids[i]);
		if (!pb) continue;
		auto pforms = pb->pforms.Lock();
		for (stduint j = 0; j < pforms->Count(); j++) {
			if ((*pforms)[j] == pfrm) {
				(*pforms)[j] = nullptr;
			}
		}
		ProcessBlock::Release(pb);
	}
}

static stduint ProcFormsCount(ProcessBlock* pb) {
	auto pforms = pb->pforms.Lock();
	return pforms->Count();
}

static SheetTrait* ProcFormsGet(ProcessBlock* pb, stduint idx) {
	auto pforms = pb->pforms.Lock();
	return idx < pforms->Count() ? (*pforms)[idx] : nullptr;
}

static void ProcFormsSet(ProcessBlock* pb, stduint idx, SheetTrait* value) {
	auto pforms = pb->pforms.Lock();
	if (idx < pforms->Count()) {
		(*pforms)[idx] = value;
	}
}

static stdsint ProcFormsFindEmptyOrAppend(ProcessBlock* pb) {
	auto pforms = pb->pforms.Lock();
	for (stduint i = 0; i < pforms->Count(); i++) {
		if ((*pforms)[i] == nullptr) {
			return i;
		}
	}
	if (pforms->Count() < DEFAULT_FILES_LIMIT) {
		stduint slot_idx = pforms->Count();
		pforms->Append(nullptr);
		return slot_idx;
	}
	return -1;
}

// Destroy one detached vconsole/vtty node.
static void DestroyVconsoleNode(Dnode* nod) {
	if (!nod) return;
	extern Mutex console_waiters_mutex;
	MutexLocal guard(&console_waiters_mutex);
	auto pcon = (uni::VideoConsole2*)nod->offs;
	if (pcon) {
		pcon->Stop();
		delete pcon;
		nod->offs = nullptr;
	}
	extern Dchain vttys;
	vttys.Remove(nod);
}

// Resolve a Console_t base pointer back to its vtty node.
static Dnode* FindVconsoleNodeByConsole(Console_t* con) {
	if (!con) return nullptr;
	extern Dchain vttys;
	for (auto nod = vttys.Root(); nod; nod = nod->next) {
		if (nod->offs == (pureptr_t)con) {
			return nod;
		}
	}
	return nullptr;
}

static void CleanupAndDestroyVconsoleByConsole(Console_t* con) {
	Dnode* nod = FindVconsoleNodeByConsole(con);
	if (!nod) return;
	CleanupTTYReferences(nod);
	DestroyVconsoleNode(nod);
}

// DetachForm - runs only in Graphic thread, no lock needed.
// Detaches one Form subtree from GUI roots, clears graf input references.
Rectangle Consman::DetachForm(::uni::Witch::Form* pfrm, SheetTrait* exact_sheet) {
	if (!pfrm) return Rectangle{};

	Rectangle area = pfrm->sheet_area;

	// Clear runtime input refs so input paths cannot repopulate them before the subtree is detached.
	if (Consman::last_click_sheet &&
		(IsSheetInSubtreeOrSelf(Consman::last_click_sheet, pfrm) ||
		 Consman::last_click_sheet == exact_sheet)) {
		Consman::last_click_sheet = nullptr;
	}
	if (Cursor::moving_sheet &&
		(IsSheetInSubtreeOrSelf(Cursor::moving_sheet, pfrm) ||
		 Cursor::moving_sheet == exact_sheet)) {
		Cursor::moving_sheet = nullptr;
	}

	global_layman.Lock()->UnregisterTimer(pfrm);
	LayerManager* parent = pfrm->refSheetParent();
	if (parent) parent->Remove(pfrm);
	global_layman.Lock()->Remove(pfrm);
	pfrm->refSheetParent() = nullptr;
	DetachLayerChildren(static_cast<LayerManager*>(pfrm));
	// Also detach Form's sheet_node.subf chain (close_btn, title_bar, client_area)
	for (auto child = pfrm->refSheetNode().subf; child; child = child->next) {
		if (!child->offs) continue;
		auto sheet = cast<SheetTrait*>(child->offs);
		sheet->refSheetParent() = nullptr;
		global_layman.Lock()->UnregisterTimer(sheet);
	}
	return area;
}

static void FocusTopFormAfterCloseIfNeeded();

// SwitchForm - runs only in Graphic thread, no lock needed.
void Consman::SwitchForm(SheetTrait* pfrm) {
	if (Consman::last_click_sheet && Consman::last_click_sheet != pfrm) {
		Consman::last_click_sheet->onrupt(SheetEvent::onLeave, Point(0, 0), 1);
	}
	if (pfrm) {
		pfrm->onrupt(SheetEvent::onClick, Point(0, 0), 0);
	}
	Consman::last_click_sheet = pfrm;

	if (!pfrm) return;

	{
		auto layman = global_layman.Lock();
		layman->RaiseSheet(pfrm);
	}
	SafeLaymanUpdate(pfrm, Rectangle(Point(0, 0), pfrm->sheet_area.getSize()));
}

// MinimizeForm - runs only in Graphic thread, no lock needed.
void Consman::MinimizeForm(::uni::Witch::Form* pfrm) {
	if (!pfrm || pfrm->state == ::uni::Witch::FormState::Minimized) return;

	Rectangle area = pfrm->sheet_area;

	// Clear runtime input refs so input paths do not reference minimized form
	if (Consman::last_click_sheet &&
		(IsSheetInSubtreeOrSelf(Consman::last_click_sheet, pfrm) ||
		 Consman::last_click_sheet == pfrm)) {
		Consman::last_click_sheet = nullptr;
	}
	if (Cursor::moving_sheet &&
		(IsSheetInSubtreeOrSelf(Cursor::moving_sheet, pfrm) ||
		 Cursor::moving_sheet == pfrm)) {
		Cursor::moving_sheet = nullptr;
	}

	LayerManager* parent = pfrm->refSheetParent();
	if (parent) parent->Remove(pfrm);
	global_layman.Lock()->Remove(pfrm);
	pfrm->refSheetParent() = nullptr;
	pfrm->state = ::uni::Witch::FormState::Minimized;

	// Refresh background where form was displayed
	SafeLaymanUpdate(nullptr, area);

	// Switch focus to remaining top form
	FocusTopFormAfterCloseIfNeeded();
}

Rectangle Consman::GetWorkArea() {
	Size2 scr_size;
	stduint bottom_dock_h = 0;
	stduint top_dock_h = 0;
	{
		auto layman = global_layman.Lock();
		scr_size = layman->window.getSize();
		for (auto nod = layman->subf; nod; nod = nod->next) {
			if (!nod->offs || nod->offs == global_desktop || nod->offs == Cursor::global_cursor) continue;
			auto f = static_cast<::uni::Witch::Form*>(nod->offs);
			if (f->is_dock) {
				if (f->sheet_area.y == 0 && f->sheet_area.height < scr_size.y) {
					if (f->sheet_area.height > top_dock_h) top_dock_h = f->sheet_area.height;
				} else if (f->sheet_area.y + f->sheet_area.height >= scr_size.y) {
					if (f->sheet_area.height > bottom_dock_h) bottom_dock_h = f->sheet_area.height;
				}
			}
		}
	}
	stduint work_y = top_dock_h;
	stduint work_h = scr_size.y > (bottom_dock_h + top_dock_h) ? scr_size.y - (bottom_dock_h + top_dock_h) : scr_size.y;
	return Rectangle(Point(0, work_y), Size2(scr_size.x, work_h));
}

// MaximizeForm - runs only in Graphic thread, no lock needed.
void Consman::MaximizeForm(::uni::Witch::Form* pfrm) {
	if (!pfrm || pfrm->is_dock) return;

	if (pfrm->isMaximized()) {
		// Restore to normal size
		Rectangle old_rect = pfrm->sheet_area;
		Rectangle new_rect = pfrm->normal_rect;
		if (new_rect.width < 50 || new_rect.height < 30) {
			new_rect = Rectangle(Point(100, 100), Size2(400, 300));
		}
		pfrm->SetMaximized(false);
		Color* new_buf = new Color[new_rect.getArea()];
		if (new_buf) {
			if (pfrm->sheet_buffer) delete[] pfrm->sheet_buffer;
			pfrm->Resize(new_rect, new_buf);
		}

		SheetMessage smsg;
		smsg.event = SheetEvent::onResize;
		smsg.args[0] = new_rect.width;
		smsg.args[1] = new_rect.height;
		smsg.args[2] = old_rect.width;
		smsg.args[3] = old_rect.height;
		pfrm->PushMessage(smsg);

		SafeLaymanUpdate(nullptr, old_rect);
		SafeLaymanUpdate(pfrm, new_rect);
		Consman::SwitchForm(pfrm);
	}
	else {
		// Maximize to fill screen work area (avoiding dock)
		pfrm->normal_rect = pfrm->sheet_area;
		Rectangle old_rect = pfrm->sheet_area;
		Rectangle new_rect = Consman::GetWorkArea();

		pfrm->SetMaximized(true);
		Color* new_buf = new Color[new_rect.getArea()];
		if (new_buf) {
			if (pfrm->sheet_buffer) delete[] pfrm->sheet_buffer;
			pfrm->Resize(new_rect, new_buf);
		}

		SheetMessage smsg;
		smsg.event = SheetEvent::onResize;
		smsg.args[0] = new_rect.width;
		smsg.args[1] = new_rect.height;
		smsg.args[2] = old_rect.width;
		smsg.args[3] = old_rect.height;
		pfrm->PushMessage(smsg);

		SafeLaymanUpdate(nullptr, old_rect);
		SafeLaymanUpdate(pfrm, new_rect);
		Consman::SwitchForm(pfrm);
	}
}

// RestoreForm - runs only in Graphic thread, no lock needed.
void Consman::RestoreForm(::uni::Witch::Form* pfrm) {
	if (!pfrm) return;
	if (pfrm->state == ::uni::Witch::FormState::Minimized) {
		pfrm->refSheetParent() = global_layman.unsafe_ptr();
		global_layman.Lock()->Append(pfrm);
		pfrm->state = pfrm->isMaximized() ? ::uni::Witch::FormState::Maximized : ::uni::Witch::FormState::Normal;
	}
	Consman::SwitchForm(pfrm);
}

// ---- ---- GUI message handlers (Graphic thread only) ---- ----

struct FMT_ConsoleMsg_FNEW {
	stduint pform_id;// in pforms
	Rectangle* usrp_rect;
	stduint flags;
};

static stdsint GraphicMsg_FNEW(const FMT_ConsoleMsg_FNEW* data, ProcessBlock* pb) {
	Rectangle rect;
	auto mmcp_len = MccaMemCopyP(
		&rect, NULL, true,
		data->usrp_rect, pb, false,
		sizeof(rect));
	if (mmcp_len != sizeof(rect)) {
		plogerro("GraphicMsg_FNEW: invalid data length (%u)", mmcp_len);
		return -1;
	}
	ploginfo("FNEW: new form (%u,%u)", rect.width, rect.height);
	stdsint slot_idx = ProcFormsFindEmptyOrAppend(pb);
	if (slot_idx == -1) return -1;

	auto pfrm = new ::uni::Witch::Form();
	if (!pfrm) return -1;
	pfrm->Title = (data->flags & GraphicFormStyle_Dock) ? nullptr : ((data->flags & GraphicFormStyle_Titleless) ? "Untitled" : "New Form");
	pfrm->title_visable = !(data->flags & GraphicFormStyle_Titleless);
	pfrm->is_dock = (data->flags & GraphicFormStyle_Dock) != 0;
	if ((data->flags & GraphicFormStyle_MaximizeBox) || (!(data->flags & GraphicFormStyle_Titleless) && !(data->flags & GraphicFormStyle_Dock))) {
		pfrm->EnableMaximizeBox(true);
	}
	pfrm->state = ::uni::Witch::FormState::Normal;
	pfrm->normal_rect = rect;

	Color* sheet_buffer = new Color[rect.getArea()];
	if (!sheet_buffer) {
		delete pfrm;
		return -1;
	}
	pfrm->setSheet(*global_layman.Lock(), rect, sheet_buffer);

	IC.enInterrupt(false);
	global_layman.Lock()->Append(pfrm);
	Consman::SwitchForm(pfrm);
	IC.enInterrupt(true);

	ProcFormsSet(pb, slot_idx, pfrm);
	pfrm->usrp_owner = pb;

	return slot_idx;
}

static void _CleanSingleForm(ProcessBlock* pb, stduint pform_id);

static stdsint GraphicMsg_FDEL(stduint pform_id, ProcessBlock* pb) {
	if (pform_id == ~_IMM0) {
		for (stduint i = 0, count = ProcFormsCount(pb); i < count; i++) {
			_CleanSingleForm(pb, i);
		}
		return 0;
	}
	if (!ProcFormsGet(pb, pform_id)) return -1;
	_CleanSingleForm(pb, pform_id);
	return 0;
}

static void FocusTopFormAfterCloseIfNeeded() {
	SheetTrait* top_form = nullptr;
	{
		auto layman = global_layman.Lock();
		for (auto nod = layman->subf; nod; nod = nod->next) {
			if (!nod->offs || nod->offs == global_desktop || nod->offs == Cursor::global_cursor) continue;
			auto nod_frm = static_cast<::uni::Witch::Form*>(nod->offs);
			if (!nod_frm->is_dock) {
				top_form = nod_frm;
				break;
			}
		}
	}
	if (!top_form || Consman::last_click_sheet == top_form) return;
	Consman::SwitchForm(top_form);
}

static void DestroyDetachedForm(::uni::Witch::Form* pfrm) {
	if (!pfrm) return;

	Rectangle area = pfrm->sheet_area;
	area = Consman::DetachForm(pfrm);
	// Delete VideoConsole2 children from client_area.subf
	LayerManager& client = pfrm->getClientSheet();
	while (client.subf) {
		SheetTrait* child_sheet = cast<SheetTrait*>(client.subf->offs);
		client.Remove(child_sheet);
		if (child_sheet) {
			child_sheet->refSheetParent() = nullptr;
			global_layman.Lock()->UnregisterTimer(child_sheet);
			Console_t* con_base = static_cast<Console_t*>(static_cast<uni::VideoConsole2*>(child_sheet));
			CleanupAndDestroyVconsoleByConsole(con_base);
		}
	}
	DetachLayerChildren(&pfrm->getClientSheet());
	pfrm->refSheetNode().subf = nullptr;
	SafeLaymanUpdate(nullptr, area);

	// Nullify any pforms slot still pointing at this detached Form before delete.
	CleanupFormReferences(pfrm);
	if (pfrm->sheet_buffer) {
		delete[] pfrm->sheet_buffer;
		pfrm->sheet_buffer = nullptr;
	}
	delete pfrm;
	FocusTopFormAfterCloseIfNeeded();
}

static void _CleanSingleForm(ProcessBlock* pb, stduint pform_id) {
	SheetTrait* pfrm = ProcFormsGet(pb, pform_id);
	if (!pfrm) return;

	// Recursive destroy sub-forms belonging to this process that are children of this form
	for (stduint i = 0, count = ProcFormsCount(pb); i < count; i++) {
		SheetTrait* child_form = ProcFormsGet(pb, i);
		if (child_form && child_form->refSheetParent() == (LayerManager*)pfrm) {
			_CleanSingleForm(pb, i);
		}
	}
	ProcFormsSet(pb, pform_id, nullptr);
	DestroyDetachedForm(static_cast<::uni::Witch::Form*>(pfrm));
}

void Global_CleanProcessForms(ProcessBlock* pb) {
	if (!pb) return;
	for (stduint pform_id = 0, count = ProcFormsCount(pb); pform_id < count; pform_id++) {
		_CleanSingleForm(pb, pform_id);
	}
}

static bool GuiCleanupJobContainsParent(GuiCleanupJob* job, LayerManager* parent) {
	if (!job || !parent) return false;
	for0(i, job->forms.Count()) {
		if ((LayerManager*)job->forms[i] == parent) return true;
	}
	return false;
}

static void RunGuiCleanupFormRecursive(GuiCleanupJob* job, ::uni::Witch::Form* pfrm) {
	if (!job || !pfrm) return;
	for0(i, job->forms.Count()) {
		auto child_form = job->forms[i];
		if (child_form && child_form->refSheetParent() == (LayerManager*)pfrm) {
			job->forms[i] = nullptr;
			RunGuiCleanupFormRecursive(job, static_cast<::uni::Witch::Form*>(child_form));
		}
	}
	DestroyDetachedForm(pfrm);
}

static void RunGuiCleanupJob(GuiCleanupJob* job) {
	if (!job) return;
	for0(i, job->forms.Count()) {
		auto form = job->forms[i];
		if (!form) continue;
		auto parent = form->refSheetParent();
		if (parent && GuiCleanupJobContainsParent(job, parent)) {
			continue;
		}
		job->forms[i] = nullptr;
		RunGuiCleanupFormRecursive(job, static_cast<::uni::Witch::Form*>(form));
	}
	delete job;
}

void QueueGuiCleanupForProcess(ProcessBlock* pb) {
	if (!pb) return;
	auto job = new GuiCleanupJob();
	if (!job) {
		plogerro("QueueGuiCleanupForProcess: alloc job failed for pid=%u", pb->pid);
		return;
	}
	job->pid = pb->pid;
	{
		auto pforms = pb->pforms.Lock();
		for0(i, pforms->Count()) {
			auto form = (*pforms)[i];
			if (form) {
				job->forms.Append(form);
				(*pforms)[i] = nullptr;
			}
		}
		pforms->Clear();
	}
	if (!job->forms.Count()) {
		delete job;
		return;
	}
	if (!pending_gui_cleanup_jobs.Lock()->Enqueue(job)) {
		plogerro("QueueGuiCleanupForProcess: enqueue job failed for pid=%u", job->pid);
		delete job;
	}
}

static stdsint GraphicMsg_FBID(const FMT_ConsoleMsg_FBID* data, ProcessBlock* pb) {
	::uni::Witch::Form* pf = static_cast<::uni::Witch::Form*>(ProcFormsGet(pb, data->pform_id));
	if (!pf) return -1;

	pf->usrp_buffer = data->usrp_buffer;
	pf->usrp_owner = pb;

	return 0;
}

#if defined(_MCU_STM32H7x) && !CONFIG_ENABLE_MMU
static DeviceGraphicProcessRuntime* GraphicGetScreenProcess(SheetTrait* target, uni::GraphicProcessCapability features) {
	if (!target) return nullptr;
	uni::VideoDevice* screen = nullptr;
	{
		auto layman = global_layman.Lock();
		for (auto* parent = target->refSheetParent(); parent; parent = parent->refSheetParent()) {
			if (parent != global_layman.unsafe_ptr()) continue;
			screen = Consman::current_video_device;
			break;
		}
	}
	if (!screen) return nullptr;
	const auto* processors = Devsman::GetScreenGraphicProcesses(*screen);
	for (stduint i = 0; processors && i < processors->Count(); ++i) {
		auto* node = *static_cast<DeviceNode* const*>(processors->Locate(i));
		if (!node || (node->fields.rcc_state != DeviceRccState::Enabled && node->fields.rcc_state != DeviceRccState::NotApplicable)) continue;
		auto* runtime = Devsman::GetGraphicProcessRuntime(node);
		if (!runtime) continue;
		// Capability selection and hardware waits run after the layer-manager spinlock has been released.
		MutexLocal guard(&runtime->mutex);
		const auto capabilities = runtime->process.GetCapabilities();
		if (uni::GraphicProcessHasCapability(capabilities.features, features) &&
			!uni::GraphicProcessHasCapability(capabilities.features, uni::GraphicProcessCapability::Async)) return runtime;
	}
	return nullptr;
}

// Keep the borrowed image descriptors off the Graphic thread's stack.
struct GraphicFupdBlitWork {
	uni::GraphicImageView source;
	uni::GraphicImageView destination;
	uni::GraphicProcessRequest request{uni::GraphicBlitRequest{}};
};

static uni::GraphicProcessStatus GraphicFupdCopyRow(DeviceGraphicProcessRuntime& runtime, GraphicFupdBlitWork& work, Color* destination, const Color* source, stduint pixels) {
	if (!pixels || pixels > ~stduint(0) / sizeof(Color)) return uni::GraphicProcessStatus::Unsupported;
	if (stduint(source) % sizeof(Color) || stduint(destination) % sizeof(Color)) return uni::GraphicProcessStatus::Unsupported;
	const stduint bytes = pixels * sizeof(Color);
	// RM0433 bus matrix: the current boards' SDRAM and allocator SRAM1 are DMA2D-accessible; TCM is not.
	const uni::Slice ranges[] = { { stduint(source), bytes }, { stduint(destination), bytes } };
	for (const auto& range : ranges) {
		const bool sdram = range.address >= 0xC0100000u && range.address < 0xC2000000u && range.length <= 0xC2000000u - range.address;
		const bool sram = range.address >= 0x30000000u && range.address < 0x30010000u && range.length <= 0x30010000u - range.address;
		if (!sdram && !sram) return uni::GraphicProcessStatus::Unsupported;
	}
	const stduint line_bytes = uni::L1C.getDCacheLineSize();
	if (!line_bytes || (line_bytes & (line_bytes - 1)) || line_bytes % sizeof(Color)) return uni::GraphicProcessStatus::Unsupported;
	const stduint mask = line_bytes - 1;
	const stduint head_bytes = minof((line_bytes - (stduint(destination) & mask)) & mask, bytes);
	const stduint dma_bytes = (bytes - head_bytes) & ~mask;
	const stduint head_pixels = head_bytes / sizeof(Color);
	const stduint dma_pixels = dma_bytes / sizeof(Color);
	if (dma_pixels < 16) return uni::GraphicProcessStatus::Unsupported;

	MutexLocal guard(&runtime.mutex);
	auto& process = runtime.process;
	const auto capabilities = process.GetCapabilities();
	if (!uni::GraphicProcessHasCapability(capabilities.features, uni::GraphicProcessCapability::Blit) ||
		uni::GraphicProcessHasCapability(capabilities.features, uni::GraphicProcessCapability::Async)) return uni::GraphicProcessStatus::Unsupported;

	// AN4839: give the driver only full destination cache lines, excluding CPU-written row edges and neighboring objects.
	auto& input = work.source;
	input.buffer.address = source + head_pixels;
	input.buffer.size = dma_bytes;
	input.size = Size2(dma_pixels, 1);
	input.format = uni::PixelFormat::ARGB8888;
	input.alpha_mode = uni::GraphicAlphaMode::Straight;
	input.planes[0].pitch = dma_bytes;
	input.planes[0].length = dma_bytes;
	auto& output = work.destination;
	output.buffer.address = destination + head_pixels;
	output.buffer.size = dma_bytes;
	output.buffer.access = uni::GraphicBufferAccess::ReadWrite;
	output.size = input.size;
	output.format = input.format;
	output.alpha_mode = input.alpha_mode;
	output.planes[0].pitch = dma_bytes;
	output.planes[0].length = dma_bytes;
	auto& blit = work.request.blit;
	blit.source = &input;
	blit.destination = &output;
	blit.source_rectangle = Rectangle(Point(0, 0), input.size);
	blit.destination_point = Point(0, 0);
	uni::GraphicProcessTicket ticket;
	const auto submitted = process.Submit(work.request, ticket);
	if (submitted != uni::GraphicProcessStatus::Success) return submitted;

	uni::GraphicProcessCompletion completion;
	const auto queried = process.Query(ticket, completion);
	const bool terminal = completion.status == uni::GraphicProcessStatus::Success ||
		completion.status == uni::GraphicProcessStatus::Failed ||
		completion.status == uni::GraphicProcessStatus::Timeout ||
		completion.status == uni::GraphicProcessStatus::Cancelled;
	// A missing terminal result must not permit CPU fallback or return the borrowed source to the application.
	if (queried != uni::GraphicProcessStatus::Success || !terminal) {
		printlog(_LOG_FATAL, "[FUPD] DMA2D completion unconfirmed query=%u job=%u error=%08X",
			(unsigned)queried, (unsigned)completion.status, (unsigned)completion.device_error);
		IC.enInterrupt(false);
		for (;;) HALT();
	}
	const auto released = process.Release(ticket);
	if (completion.status != uni::GraphicProcessStatus::Success || released != uni::GraphicProcessStatus::Success) {
		plogwarn("[FUPD] DMA2D copy failed job=%u error=%08X release=%u; using CPU",
			(unsigned)completion.status, (unsigned)completion.device_error, (unsigned)released);
		return uni::GraphicProcessStatus::Failed;
	}

	// Submit has finished source Clean and destination cache handoff before the CPU copies either edge.
	if (head_bytes) MemCopyN(destination, source, head_bytes);
	const stduint tail_offset = head_pixels + dma_pixels;
	const stduint tail_bytes = bytes - head_bytes - dma_bytes;
	if (tail_bytes) MemCopyN(destination + tail_offset, source + tail_offset, tail_bytes);
	return uni::GraphicProcessStatus::Success;
}

// Fill descriptors are reused across the rows of one rectangle, without growing the Graphic thread's stack.
struct GraphicFillWork {
	uni::GraphicImageView destination;
	uni::GraphicProcessRequest request{uni::GraphicFillRequest{}};
};

static uni::GraphicProcessStatus GraphicFillRow(DeviceGraphicProcessRuntime& runtime, GraphicFillWork& work, Color* destination, stduint pixels, Color color) {
	if (!pixels || pixels > ~stduint(0) / sizeof(Color) || stduint(destination) % sizeof(Color)) return uni::GraphicProcessStatus::Unsupported;
	const stduint bytes = pixels * sizeof(Color);
	const stduint address = stduint(destination);
	// RM0433 bus matrix: restrict transfers to the current boards' allocator SDRAM and SRAM1 ranges.
	const bool sdram = address >= 0xC0100000u && address < 0xC2000000u && bytes <= 0xC2000000u - address;
	const bool sram = address >= 0x30000000u && address < 0x30010000u && bytes <= 0x30010000u - address;
	if (!sdram && !sram) return uni::GraphicProcessStatus::Unsupported;
	const stduint line_bytes = uni::L1C.getDCacheLineSize();
	if (!line_bytes || (line_bytes & (line_bytes - 1)) || line_bytes % sizeof(Color)) return uni::GraphicProcessStatus::Unsupported;
	const stduint mask = line_bytes - 1;
	const stduint head_bytes = minof((line_bytes - (address & mask)) & mask, bytes);
	const stduint dma_bytes = (bytes - head_bytes) & ~mask;
	const stduint head_pixels = head_bytes / sizeof(Color);
	const stduint dma_pixels = dma_bytes / sizeof(Color);
	if (dma_pixels < 16) return uni::GraphicProcessStatus::Unsupported;

	MutexLocal guard(&runtime.mutex);
	auto& process = runtime.process;
	const auto capabilities = process.GetCapabilities();
	if (!uni::GraphicProcessHasCapability(capabilities.features, uni::GraphicProcessCapability::Fill) ||
		uni::GraphicProcessHasCapability(capabilities.features, uni::GraphicProcessCapability::Async)) return uni::GraphicProcessStatus::Unsupported;

	// AN4839: exclude partial cache lines so invalidation cannot discard adjacent CPU-written pixels or objects.
	auto& output = work.destination;
	output.buffer.address = destination + head_pixels;
	output.buffer.size = dma_bytes;
	output.buffer.access = uni::GraphicBufferAccess::ReadWrite;
	output.size = Size2(dma_pixels, 1);
	output.format = uni::PixelFormat::ARGB8888;
	output.alpha_mode = uni::GraphicAlphaMode::Straight;
	output.planes[0].pitch = dma_bytes;
	output.planes[0].length = dma_bytes;
	work.request.fill.destination = &output;
	work.request.fill.rectangle = Rectangle(Point(0, 0), output.size);
	work.request.fill.color = color;
	uni::GraphicProcessTicket ticket;
	const auto submitted = process.Submit(work.request, ticket);
	if (submitted != uni::GraphicProcessStatus::Success) return submitted;

	uni::GraphicProcessCompletion completion;
	const auto queried = process.Query(ticket, completion);
	const bool terminal = completion.status == uni::GraphicProcessStatus::Success ||
		completion.status == uni::GraphicProcessStatus::Failed ||
		completion.status == uni::GraphicProcessStatus::Timeout ||
		completion.status == uni::GraphicProcessStatus::Cancelled;
	if (queried != uni::GraphicProcessStatus::Success || !terminal) {
		printlog(_LOG_FATAL, "[GRAPHIC] DMA2D fill completion unconfirmed query=%u job=%u error=%08X",
			(unsigned)queried, (unsigned)completion.status, (unsigned)completion.device_error);
		IC.enInterrupt(false);
		for (;;) HALT();
	}
	const auto released = process.Release(ticket);
	if (completion.status != uni::GraphicProcessStatus::Success || released != uni::GraphicProcessStatus::Success) {
		plogwarn("[GRAPHIC] DMA2D fill failed job=%u error=%08X release=%u; using CPU",
			(unsigned)completion.status, (unsigned)completion.device_error, (unsigned)released);
		return uni::GraphicProcessStatus::Failed;
	}

	// The synchronous driver's destination cache handoff precedes CPU writes to either edge.
	for (stduint x = 0; x < head_pixels; ++x) destination[x] = color;
	for (stduint x = head_pixels + dma_pixels; x < pixels; ++x) destination[x] = color;
	return uni::GraphicProcessStatus::Success;
}
#endif

static stdsint GraphicMsg_FUPD(const FMT_ConsoleMsg_FUPD* data, ProcessBlock* pb) {
	SheetTrait* pfrm = ProcFormsGet(pb, data->pform_id);
	if (!pfrm) return -1;

	::uni::Witch::Form* pf = static_cast<::uni::Witch::Form*>(pfrm);
	void* user_buf = pf->usrp_buffer;
	if (!user_buf || !pfrm->sheet_buffer) return -1;

	Rectangle client_area = pf->getClientArea();
	ProcessBlock* owner = (ProcessBlock*)pf->usrp_owner;
	if (!owner) owner = pb;

	Rectangle dirty_rect;
	bool has_dirty = false;
	if (data->usrp_rect) {
		if (MccaMemCopyP(
			&dirty_rect, NULL, true,
			data->usrp_rect, pb, false,
			sizeof(dirty_rect)) == sizeof(dirty_rect)) {
			has_dirty = true;
		}
	}

	if (has_dirty) {
		if (dirty_rect.x >= client_area.width || dirty_rect.y >= client_area.height) {
			return 0;
		}
		stduint end_x = dirty_rect.x + dirty_rect.width;
		if (end_x < dirty_rect.x || end_x > client_area.width) {
			dirty_rect.width = client_area.width - dirty_rect.x;
		}
		stduint end_y = dirty_rect.y + dirty_rect.height;
		if (end_y < dirty_rect.y || end_y > client_area.height) {
			dirty_rect.height = client_area.height - dirty_rect.y;
		}
		if (dirty_rect.width == 0 || dirty_rect.height == 0) {
			return 0;
		}
	} else {
		dirty_rect.x = 0;
		dirty_rect.y = 0;
		dirty_rect.width = client_area.width;
		dirty_rect.height = client_area.height;
	}

	#if defined(_MCU_STM32H7x) && !CONFIG_ENABLE_MMU
	DeviceGraphicProcessRuntime* runtime = nullptr;
	uni::UniquePtr<GraphicFupdBlitWork> work;
	// Only borrow this caller's flat image/heap; the existing IPC process reference keeps its allocation alive.
	if (owner == pb && dirty_rect.width >= 16 && dirty_rect.height &&
		client_area.x <= pfrm->sheet_area.width && client_area.width <= pfrm->sheet_area.width - client_area.x &&
		client_area.y <= pfrm->sheet_area.height && client_area.height <= pfrm->sheet_area.height - client_area.y &&
		client_area.width <= ~stduint(0) / sizeof(Color) && pfrm->sheet_area.width <= ~stduint(0) / sizeof(Color)) {
		const stduint source_pitch = client_area.width * sizeof(Color);
		const stduint destination_pitch = pfrm->sheet_area.width * sizeof(Color);
		if (source_pitch && destination_pitch && client_area.height <= ~stduint(0) / source_pitch &&
			pfrm->sheet_area.height <= ~stduint(0) / destination_pitch) {
			const stduint source_bytes = source_pitch * client_area.height;
			const stduint destination_bytes = destination_pitch * pfrm->sheet_area.height;
			const stduint source_address = stduint(user_buf);
			const stduint destination_address = stduint(pfrm->sheet_buffer);
			const auto& image = pb->load_slices[0];
			if (source_address <= ~stduint(0) - source_bytes && destination_address <= ~stduint(0) - destination_bytes &&
				source_address >= image.address && source_address - image.address <= image.length &&
				source_bytes <= image.length - (source_address - image.address) &&
				(source_address + source_bytes <= destination_address || destination_address + destination_bytes <= source_address)) {
				runtime = GraphicGetScreenProcess(pfrm, uni::GraphicProcessCapability::Blit);
				if (runtime) work.reset(new (std::nothrow_t{}) GraphicFupdBlitWork);
			}
		}
	}
	#endif
	// Copy user pixels directly into Form's sheet_buffer at client area + dirty rect offset
	for (stduint i = 0; i < dirty_rect.height; i++) {
		Color* dst = pfrm->sheet_buffer + (client_area.y + dirty_rect.y + i) * pfrm->sheet_area.width + (client_area.x + dirty_rect.x);
		Color* src = (Color*)user_buf + (dirty_rect.y + i) * client_area.width + dirty_rect.x;
		bool copied = false;
		#if defined(_MCU_STM32H7x) && !CONFIG_ENABLE_MMU
		if (runtime && work) {
			const auto status = GraphicFupdCopyRow(*runtime, *work, dst, src, dirty_rect.width);
			copied = status == uni::GraphicProcessStatus::Success;
			if (!copied && status != uni::GraphicProcessStatus::Unsupported) runtime = nullptr;
		}
		#endif
		if (!copied) {
			MccaMemCopyP(
				dst, NULL, true,
				src, owner, false,
				dirty_rect.width * sizeof(Color));
		}
	}

	Rectangle update_rect(
		Point(client_area.x + dirty_rect.x, client_area.y + dirty_rect.y),
		Size2(dirty_rect.width, dirty_rect.height)
	);
	SafeLaymanUpdate(pfrm, update_rect);
	return 0;
}

static stdsint GraphicMsg_FMSG(const FMT_ConsoleMsg_FMSG* data, ProcessBlock* pb, stduint sig_src) {
	SheetTrait* pfrm = ProcFormsGet(pb, data->pform_id);
	if (!pfrm) return -1;

	auto pf = static_cast<::uni::Witch::Form*>(pfrm);
	if (pf->msg_queue.Count()) {
		SheetMessage msg;
		pf->msg_queue.Dequeue(msg);
		MccaMemCopyP(
			data->message, pb, false,
			&msg, NULL, true,
			sizeof(msg));
		return 1; // Message fetched
	}

	if (data->if_blocked) {
		// Store blocking request to be handled later by Graphic thread
		MutexLocal waiters_guard(&console_waiters_mutex);
		blocked_form_msgs.Append({ sig_src, data->pform_id, data->message });
		RefreshConsoleBlockedStateUnlocked();
		return -2; // Signal that reply is deferred
	}

	return 0; // No message available
}

static bool GraphicGetDrawRegion(SheetTrait* form, DrawArea area, Rectangle& region) {
	if (!form || !form->sheet_buffer) return false;
	switch (area) {
	case DrawArea::Client:
		region = static_cast<::uni::Witch::Form*>(form)->getClientArea();
		break;
	case DrawArea::Window:
		region = Rectangle(Point(0, 0), form->sheet_area.getSize());
		break;
	default: return false;
	}
	return region.x <= form->sheet_area.width && region.width <= form->sheet_area.width - region.x &&
		region.y <= form->sheet_area.height && region.height <= form->sheet_area.height - region.y;
}

static bool GraphicClipDrawRectangle(Rectangle& rect, const Size2& size) {
	if ((stdsint)rect.x < 0) {
		const stduint skipped = stduint(0) - rect.x;
		if (rect.width <= skipped) return false;
		rect.width -= skipped;
		rect.x = 0;
	}
	if ((stdsint)rect.y < 0) {
		const stduint skipped = stduint(0) - rect.y;
		if (rect.height <= skipped) return false;
		rect.height -= skipped;
		rect.y = 0;
	}
	if (rect.x >= size.x || rect.y >= size.y) return false;
	if (rect.width > size.x - rect.x) rect.width = size.x - rect.x;
	if (rect.height > size.y - rect.y) rect.height = size.y - rect.y;
	return rect.width && rect.height;
}

class GraphicDrawSurface : public uni::VideoControlInterface {
	SheetTrait* form;
	Rectangle region;
	mutable Rectangle dirty;
public:
	GraphicDrawSurface(SheetTrait* form, const Rectangle& region) : form(form), region(region) {}
	Color* GetBuffer() const { return form->sheet_buffer + region.y * form->sheet_area.width + region.x; }
	stduint GetPitch() const { return form->sheet_area.width; }
	Size2 GetSize() const { return region.getSize(); }
	void RecordDirty(Rectangle rect) const {
		if (!GraphicClipDrawRectangle(rect, GetSize())) return;
		if (!dirty.width) {
			dirty = rect;
			return;
		}
		const stduint right = maxof(dirty.x + dirty.width, rect.x + rect.width);
		const stduint bottom = maxof(dirty.y + dirty.height, rect.y + rect.height);
		dirty.x = minof(dirty.x, rect.x);
		dirty.y = minof(dirty.y, rect.y);
		dirty.width = right - dirty.x;
		dirty.height = bottom - dirty.y;
	}
	void Refresh() const {
		if (!dirty.width) return;
		Rectangle rect = dirty;
		rect.x += region.x;
		rect.y += region.y;
		SafeLaymanUpdate(form, rect);
	}
	virtual void SetCursor(const Point&) const override {}
	virtual Point GetCursor() const override { return Point(0, 0); }
	virtual void DrawPoint(const Point& point, Color color) const override {
		if (point.x >= region.width || point.y >= region.height) return;
		GetBuffer()[point.y * GetPitch() + point.x] = color;
		RecordDirty(Rectangle(point, Size2(1, 1)));
	}
	virtual void DrawRectangle(const Rectangle& rect) const override {
		Rectangle clipped = rect;
		if (!GraphicClipDrawRectangle(clipped, GetSize())) return;
		#if defined(_MCU_STM32H7x) && !CONFIG_ENABLE_MMU
		DeviceGraphicProcessRuntime* runtime = nullptr;
		uni::UniquePtr<GraphicFillWork> work;
		if (clipped.width >= 16) {
			runtime = GraphicGetScreenProcess(form, uni::GraphicProcessCapability::Fill);
			if (runtime) work.reset(new (std::nothrow_t{}) GraphicFillWork);
		}
		#endif
		for (stduint y = 0; y < clipped.height; ++y) {
			Color* row = GetBuffer() + (clipped.y + y) * GetPitch() + clipped.x;
			bool filled = false;
			#if defined(_MCU_STM32H7x) && !CONFIG_ENABLE_MMU
			if (runtime && work) {
				const auto status = GraphicFillRow(*runtime, *work, row, clipped.width, rect.color);
				filled = status == uni::GraphicProcessStatus::Success;
				if (!filled && status != uni::GraphicProcessStatus::Unsupported) runtime = nullptr;
			}
			#endif
			if (!filled) for (stduint x = 0; x < clipped.width; ++x) row[x] = rect.color;
		}
		RecordDirty(clipped);
	}
	virtual void DrawFont(const Point&, const DisplayFont&, const String&) const override {}
	virtual Color GetColor(Point point) const override {
		if (point.x >= region.width || point.y >= region.height) return Color();
		return GetBuffer()[point.y * GetPitch() + point.x];
	}
};

static stdsint GraphicMsg_FDRW(const FMT_ConsoleMsg_FDRW* data, ProcessBlock* pb) {
	SheetTrait* pfrm = ProcFormsGet(pb, data->pform_id);
	if (!pfrm) return -1;
	Rectangle region;
	if (!GraphicGetDrawRegion(pfrm, data->area, region)) return -1;
	if (!region.width || !region.height) return 0;
	GraphicDrawSurface surface(pfrm, region);
	switch (data->shape_type) {
	case FMT_ConsoleMsg_FDRW::Shape::Point: {
		FMT_ConsoleMsg_FDRW::ShapeInfo::ColorPoint cp;
		if (MccaMemCopyP(
			&cp, NULL, true,
			data->usr_shape_info.cpoint, pb, false,
			sizeof(cp)) != sizeof(cp)) return -1;
		surface.DrawPoint(cp.po, cp.co);
		surface.Refresh();
		return 0;
	}
	case FMT_ConsoleMsg_FDRW::Shape::Line: {
		FMT_ConsoleMsg_FDRW::ShapeInfo::ColorLine cl;
		if (MccaMemCopyP(
			&cl, NULL, true,
			data->usr_shape_info.cline, pb, false,
			sizeof(cl)) != sizeof(cl)) return -1;
		const stduint sign_bit = stduint(1) << (sizeof(stduint) * 8 - 1);
		if (cl.size.x == sign_bit || cl.size.y == sign_bit) return -1;
		LayerManager lm(&surface, Rectangle(Point(0, 0), surface.GetSize()));

		Size2dif off;
		off.x = cl.size.x;
		off.y = cl.size.y;
		lm.DrawLine(cl.disp, off, cl.color);

		surface.Refresh();
		return 0;
	}
	case FMT_ConsoleMsg_FDRW::Shape::Rect: {
		Rectangle rect;
		if (MccaMemCopyP(
			&rect, NULL, true,
			data->usr_shape_info.crect, pb, false,
			sizeof(rect)) != sizeof(rect)) return -1;
		surface.DrawRectangle(rect);
		surface.Refresh();
		return 0;
	}
	default: return -1;
	}
}

static stduint GraphicGlyphCellWidth(const uni::FontEngine* font_engine, uint32 unicode_char) {
	Size2 cell_size = font_engine->GetCellSize();
	return (unicode_char >= 0x100) ? cell_size.x * 2 : cell_size.x;
}

static stdsint GraphicMsg_FCHR(const FMT_ConsoleMsg_FCHR* data, ProcessBlock* pb) {
	SheetTrait* pfrm = ProcFormsGet(pb, data->pform_id);
	if (!pfrm) return -1;
	Rectangle region;
	if (!GraphicGetDrawRegion(pfrm, data->area, region)) return -1;
	if (!region.width || !region.height) return 0;
	GraphicDrawSurface surface(pfrm, region);

	Point vertex;
	if (MccaMemCopyP(
		&vertex, NULL, true,
		data->usrp_vertex, pb, false,
		sizeof(vertex)) != sizeof(vertex)) return -1;
	String buf(String::Charset::UTF8, 256);
	if (!MccaStrCopyP(buf.reflect(), 256, data->usrp_str, pb)) return -1;
	buf.Refresh();
	const stduint pixel_size = data->pixel_size ? data->pixel_size : 16;

	#if _GUI_FREETYPE
	extern uni::FontEngine* global_ft_engine;
	if (global_ft_engine && pixel_size != 16) {
		if (!pfrm->sheet_buffer) return -1;
		Rectangle dirty_rect;
		const bool success = DrawFreeTypeString(surface.GetBuffer(), surface.GetPitch(), surface.GetSize(), vertex,
			buf, data->color, pixel_size, dirty_rect);
		surface.RecordDirty(dirty_rect);
		surface.Refresh();
		return success ? 0 : -1;
	}
	if (pixel_size != 16) return -1;
	uni::BitmapFontEngine bitmap_engine(1);
	const uni::FontEngine* font_engine = global_ft_engine ? global_ft_engine : &bitmap_engine;
	#else
	if (pixel_size != 16) return -1;
	uni::BitmapFontEngine bitmap_engine(1);
	const uni::FontEngine* font_engine = &bitmap_engine;
	#endif

	Size2 cell_size = font_engine->GetCellSize();
	stduint text_width = 0;
	for (auto unicode_char : buf.chars()) {
		#if _GUI_FREETYPE
		if (!global_ft_engine && (unicode_char < 32 || unicode_char >= 127)) continue;
		#else
		if (unicode_char < 32 || unicode_char >= 127) continue;
		#endif
		text_width += GraphicGlyphCellWidth(font_engine, (uint32)unicode_char);
	}

	if (!text_width) return 0;
	// Validate drawing bounds to prevent heap corruption.
	Rectangle dirty_rect(vertex, Size2(text_width, cell_size.y));
	if (!GraphicClipDrawRectangle(dirty_rect, surface.GetSize())) return 0;

	Color transparent_bg = {};
	stduint x = vertex.x;
	for (auto unicode_char : buf.chars()) {
		#if _GUI_FREETYPE
		if (!global_ft_engine && (unicode_char < 32 || unicode_char >= 127)) continue;
		#else
		if (unicode_char < 32 || unicode_char >= 127) continue;
		#endif
		const stduint width = GraphicGlyphCellWidth(font_engine, (uint32)unicode_char);
		if (x < region.width && width <= region.width - x &&
			vertex.y < region.height && cell_size.y <= region.height - vertex.y) {
			font_engine->DrawChar(surface.GetBuffer(), surface.GetPitch(), x, vertex.y,
				(uint32)unicode_char, data->color, transparent_bg);
		}
		else {
			Color glyph_pixels[16 * 16] = {};
			if (width > 16 || cell_size.y > 16) return -1;
			Color mask_color = data->color;
			mask_color.a = 255;
			font_engine->DrawChar(glyph_pixels, 16, 0, 0, (uint32)unicode_char, mask_color, transparent_bg);
			for (stduint gy = 0; gy < cell_size.y; ++gy) {
				for (stduint gx = 0; gx < width; ++gx) {
					if (glyph_pixels[gy * 16 + gx].a) {
						surface.DrawPoint(Point(x + gx, vertex.y + gy), data->color);
					}
				}
			}
		}
		x += width;
	}

	surface.RecordDirty(dirty_rect);
	surface.Refresh();
	return 0;
}

static stdsint GraphicMsg_FTIM(stduint pform_id, stduint ms, ProcessBlock* pb) {
	SheetTrait* pfrm = ProcFormsGet(pb, pform_id);
	if (!pfrm) return -1;

	stduint period = ms * CONFIG_SysTickFreq / 1000;
	if (ms && !period) period = 1;

	global_layman.Lock()->UnregisterTimer(pfrm);
	if (period) {
		global_layman.Lock()->RegisterTimer(pfrm);
		pfrm->timer_timeout_period = period;
		pfrm->timer_timeout_tick = tick + period;
		ploginfo("Timer set for form %u: period %u ticks", pform_id, period);
	}
	else {
		pfrm->timer_timeout_period = 0;
	}

	return 0;
}

static stdsint GraphicMsg_FSIZ(Size2* usrp_size, ProcessBlock* pb) {
	if (!usrp_size) return -1;

	Size2 screen_size;
	if (Consman::current_video_device) {
		screen_size = Consman::current_video_device->GetFramebuffer().screen_size;
	}
	else {
		screen_size = global_layman.Lock()->window.getSize();
	}

	return MccaMemCopyP(
		usrp_size, pb, false,
		&screen_size, NULL, true,
		sizeof(screen_size)) == sizeof(screen_size) ? 0 : -1;
}

static stdsint GraphicMsg_FSET(const FMT_ConsoleMsg_FSET* data, ProcessBlock* pb) {
	if (!data) return -1;
	SheetTrait* st = ProcFormsGet(pb, data->pform_id);
	if (!st) return -1;
	auto pfrm = static_cast<::uni::Witch::Form*>(st);

	switch (data->prop) {
	case 1: { // 1: Title
		if (!data->value) return -1;
		String buf(String::Charset::UTF8, 256);
		if (!MccaStrCopyP(buf.reflect(), 256,
			(const char*)data->value, pb)) return -1;
		buf.Refresh();
		pfrm->setTitle(buf);
		return 0;
	}
	default:
		return -1;
	}
}

// CreateVconsole - runs only in Graphic thread, no lock needed.
static uni::BitmapFontEngine fallback_engine(1);

static const uni::FontEngine* GetGuiFontEngine() {
	#if _GUI_FREETYPE
	extern uni::FontEngine* global_ft_engine;
	if (global_ft_engine) return global_ft_engine;
	#endif
	return &fallback_engine;
}

_RET_CreateVconsole Consman::CreateVconsole(const Rectangle& rect, rostr title) {
	_RET_CreateVconsole ret;
	auto pcon = new VideoConsole2(NULL,
		Rectangle(Point(2, 2), Size2(rect.width - 6, rect.height - 24)),
		Color::White, 0xFF111111
	);
	#if _MCCA == 0x8632
	pcon->setBellHandler(BuzzerBell);
	#endif

	pcon->setFontEngine(GetGuiFontEngine());

	ret.pcon = pcon;
	auto text_buf = new BufferChar[pcon->getCols() * pcon->getRows()];
	auto line_buf = new Color[pcon->getLineBufferSize()];
	if (!text_buf || !line_buf) {
		delete[] text_buf;
		delete[] line_buf;
		delete pcon;
		plogerro("?");
		return ret;
	}
	pcon->setBuffers(nullptr, text_buf, line_buf);

	auto pform = new ::uni::Witch::Form();
	if (!pform) {
		delete pcon;
		plogerro("?");
		return ret;
	}
	ret.pform = pform;
	pform->Title = title;
	pcon->InitializeSheet(*pform, pcon->window.getVertex(), pcon->window.getSize());
	pcon->Clear();
	pform->AppendControl(pcon);
	Color* form_buf = new Color[rect.getArea()];
	pform->setSheet(*global_layman.Lock(), rect, form_buf);
	pform->setFocus(pcon);
	// ploginfo("CreateVconsole: form ready");

	global_layman.Lock()->Append(pform);
	Consman::SwitchForm(pform);
	// ploginfo("CreateVconsole: attached to layman");

	pcon->Start();

	extern Dchain vttys;
	Dnode* pnode = VTTY_Append(pcon);
	ret.tty_node = pnode;
	ret.tty_no = pnode ? vttys.Locate((pureptr_t)pcon, false) : 0;
	// ploginfo("CreateVconsole: done tty_no=%u", ret.tty_no);

	#ifdef _TEST_PCSpeaker
	pcon->OutChar('\a');
	#endif

	return ret;
}

// RemoveVconsole - runs only in Graphic thread, no lock needed.
void Consman::RemoveVconsole(Dnode* nod) {
	if (!nod) return;
	auto pcon = (uni::VideoConsole2*)nod->offs;
	auto pclient = pcon ? pcon->refSheetParent() : nullptr;
	auto pfrm = pclient ? static_cast<uni::Witch::Form*>(pclient->refSheetParent()) : nullptr;
	Rectangle area = pfrm ? pfrm->sheet_area : (pclient ? pclient->sheet_area : Rectangle{});

	if (pcon) {
		global_layman.Lock()->UnregisterTimer(pcon);
	}
	if (pclient) {
		pclient->Remove(pcon);
	}
	if (pfrm) {
		area = Consman::DetachForm(pfrm, pcon);
		DetachLayerChildren(&static_cast<uni::Witch::Form*>(pfrm)->getClientSheet());
		pfrm->refSheetNode().subf = nullptr;
	}

	if (area.width || area.height) {
		SafeLaymanUpdate(nullptr, area);
	}

	// Phase 2: clean process ownership and blocked-waiter bookkeeping
	CleanupFormReferences(pfrm);
	CleanupTTYReferences(nod);

	// Phase 3: destroy detached objects
	DestroyVconsoleNode(nod);
	if (pfrm) {
		if (pfrm->sheet_buffer) {
			delete[] pfrm->sheet_buffer;
			pfrm->sheet_buffer = nullptr;
		}
		delete pfrm;
	}
}

#endif // _GUI_ENABLE

// ---- ---- Graphic Thread Main Loop ---- ----

static bool GraphicMsgIsDriverControl(GraphicMsg msg) {
	switch (msg) {
	case GraphicMsg::DRV_ATTACH:
	case GraphicMsg::DRV_DETACH:
	case GraphicMsg::DRV_SETMODE:
	case GraphicMsg::DRV_FLUSH:
	case GraphicMsg::HOST_SET_RESOLUTION:
		return true;
	default:
		return false;
	}
}

static bool GraphicMsgSourceCanControlDriver(const ProcessBlock* pb) {
	return pb && pb->ring == RING_S;
}

#if (_MCCA & 0xFF00) == 0x8600
static stdsint GraphicMsg_HOST_SET_RESOLUTION(stduint source,
	uint32 width, uint32 height) {
	DeviceNode* source_node = Devsman::FindOwnedNode(source);
	if (!source_node || source_node->fields.vendor_id != 0x15ADu ||
		source_node->fields.device_id != 0x0740u || !width || !height) return -1;

	DeviceNode* video_node = Devsman::FindPCIDeviceByVendorDevice(
		0x15ADu, 0x0405u);
	if (!video_node || !video_node->fields.binding.driver_data) return -1;
	auto* dev = static_cast<VideoDevice*>(
		video_node->fields.binding.driver_data);
	const Size2 current = dev->GetFramebuffer().screen_size;
	if (current.x == width && current.y == height) return 0;
	if (!dev->setMode(uni::VideoMode{
		uni::Point2(width, height), uni::PixelFormat::ARGB8888, 0, 0})) return -1;
	if (!Consman::AdoptVideoDevice(dev)) return -1;
	ploginfo("[Graphic] VMware resolution changed to %ux%u", width, height);
	return 0;
}
#endif

void serv_graf_loop() {
	SysMessage msg;// Inner Module Message System
	#if _GUI_ENABLE == 0
	if (auto th = Taskman::CurrentTB()) {
		th->Block(ThreadBlock::BlockReason::BR_Waiting);
	}
	while (true) {
		Taskman::Halt(); // Sleep the CPU core until the next interrupt
		Taskman::Schedule(true);// yield
	}
	#else
	global_layman.Lock()->lazy_update = _GUI_DOUBLE_BUFFER;// Only enable lazy mode if double buffering is enabled
	if (!_GUI_DOUBLE_BUFFER) plogwarn("[GRAPHIC] _GUI_DOUBLE_BUFFER OFF");

	#if (_MCCA == 0x8632) || (_MCCA == 0x8664) || (_MCCA & 0xFFFF) == 0x2032
	while (true) {
		GuiCleanupJob* cleanup_job = nullptr;
		if (PopGuiCleanupJob(cleanup_job)) {
			RunGuiCleanupJob(cleanup_job);
			continue;
		}
		#if defined(_MCU_STM32H7x)
		RgbLcd_PumpPresentation();
		#endif
		const bool has_touch_frame = PumpTouchDevices();
		if (has_touch_frame) Consman::WakeBlockedWaiters();
		// Priority 1: check internal interrupt queue (non-blocking)
		bool has_int_msg = false;
		{
			auto msg_queue = message_queue_conv.Lock();
			has_int_msg = msg_queue->Count() > 0;
			if (has_int_msg) msg_queue->Dequeue(msg);
		}

		if (has_int_msg) {
			// Handle interrupt messages - no lock needed, Graphic thread is sole GUI owner
			switch (msg.type) {
			case SysMessage::RUPT_TIMER:
				if (Consman::ento_gui) {
					global_layman.Lock()->CheckTimers(tick);
				}
				has_pending_timer = false;
				Consman::WakeBlockedWaiters();
				break;
			case SysMessage::RUPT_MOUSE:
				if (Consman::ento_gui) {
					ConsumeMouseForGraphic(msg.args.mou_event);
				}
				Consman::WakeBlockedWaiters();
				break;
			case SysMessage::RUPT_KBD:
				#if (_MCCA & 0xFF00) == 0x8600
				// PS/2 and USB share modifier, LED, hotkey and focused-window processing here.
				sysmsg_kbd(msg.args.kbd_event);
				#else
				if (Consman::ento_gui && Consman::last_click_sheet) {
					auto& kbd_event = msg.args.kbd_event;
					Consman::last_click_sheet->onrupt(SheetEvent::onKeybd, Point(0, 0), &kbd_event);
				}
				#endif
				Consman::WakeBlockedWaiters();
				break;
			case SysMessage::RUPT_FLUSH:
				// Asynchronous rendering: Compose and then Flush to screen
				if (Consman::ento_gui) {
					uni::Rectangle flush_rect;
					#if defined(_MCU_STM32H7x)
					uni::Size2 source_size;
					#endif
					Color* buf = nullptr;
					{
						auto layman = global_layman.Lock();
						if (layman->pvci && layman->sheet_buffer) {
							if (msg.args.rect.w > 0 && msg.args.rect.h > 0) {
								layman->UpdateForce(nullptr, msg.args.rect.toRectangle());
								flush_rect = msg.args.rect.toRectangle();
								buf = layman->sheet_buffer;
								#if defined(_MCU_STM32H7x)
								source_size = layman->window.getSize();
								#endif
							}
						}
					}
					// Flush to hardware outside the lock to prevent MMIO livelocks
					if (buf && Consman::real_pvci) {
						bool accelerated = false;
						#if defined(_MCU_STM32H7x)
						accelerated = RgbLcd_FlushAccelerated(flush_rect, buf, source_size);
						#endif
						if (!accelerated) Consman::real_pvci->DrawPoints(flush_rect, buf);
						if (Consman::current_video_device) {
							Consman::current_video_device->Flush(flush_rect);
						}
					}
				}
				break;
			#if (_MCCA & 0xFF00) == 0x8600
			// Only the x86 keyboard driver and the PCI bus post these two events
			case SysMessage::RUPT_NEW_TERM:
			{
				ProcessBlock* shell_p = Taskman::Create((void*)&serv_shell_process, RING_M);
				if (shell_p) {
					ploginfo("Create new shell-form: pid%u", shell_p->pid);
				}
				break;
			}
			case SysMessage::RUPT_SET_RES:
			{
				VideoDevice* dev = nullptr;
				if (Consman::current_video_device == published_video_proxy) {
					dev = Consman::current_video_device;
				}
				else {
					DeviceNode* node = Devsman::FindPCIDeviceByClass(0x03, 0x00, 0x00);
					if (node && node->fields.binding.driver_data) {
						dev = static_cast<VideoDevice*>(node->fields.binding.driver_data);
					}
					if (!dev) dev = Consman::current_video_device;
				}
				if (dev && dev->setMode(uni::VideoMode{uni::Point2(msg.args.res.width, msg.args.res.height), uni::PixelFormat::ARGB8888, 0, 0})) {
					if (dev != published_video_proxy) {
						Consman::AdoptVideoDevice(dev);
						ploginfo("[Graphic] Resolution changed to %ux%u", msg.args.res.width, msg.args.res.height);
					}
				}
				break;
			}
			#endif
			default:
				plogerro("%s Unknown int message type: %d", __FUNCIDEN__, msg.type);
				break;
			}
			// After handling interrupts, check blocked form message requests
			// since new events may have queued messages for blocked forms.
			#if _GUI_ENABLE
			{
				MutexLocal waiters_guard(&console_waiters_mutex);
				for (stduint i = 0; i < blocked_form_msgs.Count(); i++) {
					auto& b = blocked_form_msgs[i];
					ProcessBlock* pb = ProcessBlock::AcquireActive(b.sig_src);
					if (!pb) {
						blocked_form_msgs.Remove(i--);
						continue;
					}
					SheetTrait* pfrm = ProcFormsGet(pb, b.pform_id);
					if (!pfrm) {
						ProcessBlock::Release(pb);
						blocked_form_msgs.Remove(i--);
						continue;
					}
					auto pf = static_cast<::uni::Witch::Form*>(pfrm);
					if (pf->msg_queue.Count()) {
						SheetMessage smsg;
						pf->msg_queue.Dequeue(smsg);
						MccaMemCopyP(
							b.usr_msg_ptr, pb, false,
							&smsg, NULL, true,
							sizeof(smsg));

						stduint val = 1;
						stduint target_sig_src = b.sig_src;
						blocked_form_msgs.Remove(i--);
						syssend_async(target_sig_src, &val, byteof(val));
					}
					ProcessBlock::Release(pb);
				}
				RefreshConsoleBlockedStateUnlocked();
			}
			#endif
			continue;// Prioritize interrupt messages
		}

		// Priority 2: try non-blocking IPC receive
		// Use TMSG to check for pending messages, then sysrecv only if available
		volatile stduint sig_type = 0, sig_src;
		volatile stduint to_args[8] = {};
		if (!syscall(syscall_t::TMSG)) {
			#if (_MCCA & 0xFFFF) == 0x2032
			// No RenderFrameFlush interrupt source here, so this thread posts its own timer tick
			static stduint graf_timer_tick = 0;
			if (Consman::ento_gui && tick - graf_timer_tick >= 10) {
				graf_timer_tick = tick;
				SysMessage timer_msg;
				timer_msg.type = SysMessage::RUPT_TIMER;
				message_queue_conv.Lock()->Enqueue(timer_msg);
			}
			#endif
			// No IPC message pending, sleep briefly then re-check interrupts
			if (!has_touch_frame) syscall(syscall_t::REST, 1, 2);
			continue;
		}
		sysrecv(ANYPROC, (void*)to_args, byteof(to_args), (usize*)&sig_type, (usize*)&sig_src);
		ProcessBlock* safe_pb = ProcessBlock::Acquire(sig_src);
		if (!safe_pb) continue;

		#if _GUI_ENABLE
		stduint ret = 0;
		const GraphicMsg gmsg = (GraphicMsg)sig_type;
		if (GraphicMsgIsDriverControl(gmsg) && !GraphicMsgSourceCanControlDriver(safe_pb)) {
			ret = (stduint)-1;
			syssend_async(sig_src, (void*)&ret, sizeof(ret));
			ProcessBlock::Release(safe_pb);
			continue;
		}
		switch (gmsg) {
		case GraphicMsg::FNEW:
			ret = GraphicMsg_FNEW((FMT_ConsoleMsg_FNEW*)to_args, safe_pb);
			syssend_async(sig_src, (void*)&ret, sizeof(ret));
			break;
		case GraphicMsg::FDEL:
		{
			ProcessBlock* pb_target = nullptr;
			bool need_release = false;
			if (sig_src < TaskCount) {
				pb_target = ProcessBlock::AcquireActiveByPID(to_args[1]);
				need_release = true;
			}
			else {
				pb_target = safe_pb;
			}
			if (pb_target) {
				ret = GraphicMsg_FDEL(to_args[0], pb_target);
				if (need_release) {
					ProcessBlock::Release(pb_target);
				}
			}
			else {
				ret = (stduint)-1;
			}
		}
		syssend_async(sig_src, (void*)&ret, sizeof(ret));
		break;
		case GraphicMsg::FBID:
			ret = GraphicMsg_FBID((FMT_ConsoleMsg_FBID*)to_args, safe_pb);
			syssend_async(sig_src, (void*)&ret, sizeof(ret));
			break;
		case GraphicMsg::FUPD:
			ret = GraphicMsg_FUPD((FMT_ConsoleMsg_FUPD*)to_args, safe_pb);
			syssend_async(sig_src, (void*)&ret, sizeof(ret));
			break;
		case GraphicMsg::FMSG:
			ret = GraphicMsg_FMSG((FMT_ConsoleMsg_FMSG*)to_args, safe_pb, sig_src);
			if ((stdsint)ret != -2) {
				syssend_async(sig_src, (void*)&ret, sizeof(ret));
			}
			break;
		case GraphicMsg::FDRW:
			ret = GraphicMsg_FDRW((FMT_ConsoleMsg_FDRW*)to_args, safe_pb);
			syssend_async(sig_src, (void*)&ret, sizeof(ret));
			break;
		case GraphicMsg::FCHR:
			ret = GraphicMsg_FCHR((FMT_ConsoleMsg_FCHR*)to_args, safe_pb);
			syssend_async(sig_src, (void*)&ret, sizeof(ret));
			break;
		case GraphicMsg::FTIM:
			ret = GraphicMsg_FTIM(to_args[0], to_args[1], safe_pb);
			syssend_async(sig_src, (void*)&ret, sizeof(ret));
			break;
		case GraphicMsg::FSIZ:
			ret = GraphicMsg_FSIZ((Size2*)to_args[0], safe_pb);
			syssend_async(sig_src, (void*)&ret, sizeof(ret));
			break;
		case GraphicMsg::FSET:
			ret = GraphicMsg_FSET((FMT_ConsoleMsg_FSET*)to_args, safe_pb);
			syssend_async(sig_src, (void*)&ret, sizeof(ret));
			break;
		case GraphicMsg::FMIN:
		{
			ProcessBlock* pb_target = nullptr;
			bool need_release = false;
			stduint target_pid = to_args[1];
			if (target_pid != 0 && target_pid != safe_pb->pid) {
				pb_target = ProcessBlock::AcquireActiveByPID(target_pid);
				need_release = true;
			}
			else {
				pb_target = safe_pb;
			}
			if (pb_target) {
				SheetTrait* st = ProcFormsGet(pb_target, to_args[0]);
				if (st) {
					Consman::MinimizeForm(static_cast<::uni::Witch::Form*>(st));
					ret = 0;
				} else {
					ret = (stduint)-1;
				}
				if (need_release) {
					ProcessBlock::Release(pb_target);
				}
			}
			else {
				ret = (stduint)-1;
			}
			syssend_async(sig_src, (void*)&ret, sizeof(ret));
			break;
		}
		case GraphicMsg::FMAX:
		{
			ProcessBlock* pb_target = nullptr;
			bool need_release = false;
			stduint target_pid = to_args[1];
			if (target_pid != 0 && target_pid != safe_pb->pid) {
				pb_target = ProcessBlock::AcquireActiveByPID(target_pid);
				need_release = true;
			}
			else {
				pb_target = safe_pb;
			}
			if (pb_target) {
				SheetTrait* st = ProcFormsGet(pb_target, to_args[0]);
				if (st) {
					Consman::MaximizeForm(static_cast<::uni::Witch::Form*>(st));
					ret = 0;
				} else {
					ret = (stduint)-1;
				}
				if (need_release) {
					ProcessBlock::Release(pb_target);
				}
			}
			else {
				ret = (stduint)-1;
			}
			syssend_async(sig_src, (void*)&ret, sizeof(ret));
			break;
		}
		case GraphicMsg::FRES:
		{
			ProcessBlock* pb_target = nullptr;
			bool need_release = false;
			stduint target_pid = to_args[1];
			if (target_pid != 0 && target_pid != safe_pb->pid) {
				pb_target = ProcessBlock::AcquireActiveByPID(target_pid);
				need_release = true;
			}
			else {
				pb_target = safe_pb;
			}
			if (pb_target) {
				SheetTrait* st = ProcFormsGet(pb_target, to_args[0]);
				if (st) {
					Consman::RestoreForm(static_cast<::uni::Witch::Form*>(st));
					ret = 0;
				} else {
					ret = (stduint)-1;
				}
				if (need_release) {
					ProcessBlock::Release(pb_target);
				}
			}
			else {
				ret = (stduint)-1;
			}
			syssend_async(sig_src, (void*)&ret, sizeof(ret));
			break;
		}
		case GraphicMsg::FENUM:
		{
			WindowInfo* usr_buf = (WindowInfo*)to_args[0];
			stduint max_count = to_args[1];
			stduint* usr_out_count = (stduint*)to_args[2];

			constexpr stduint MAX_PROCS = 128;
			stduint pids[MAX_PROCS];
			stduint proc_count = 0;
			{
				extern Spinlock scheduler_lock;
				SpinlockLocal guard(&scheduler_lock);
				for (auto pnod = Taskman::chain.Root(); pnod && proc_count < MAX_PROCS; pnod = pnod->next) {
					auto p = cast<ProcessBlock*>(pnod->offs);
					pids[proc_count++] = p->pid;
				}
			}

			::uni::Witch::Form* top_form = nullptr;
			if (Consman::last_click_sheet && Consman::last_click_sheet != global_desktop) {
				auto layman = global_layman.Lock();
				for (auto nod = layman->subf; nod; nod = nod->next) {
					if (!nod->offs || nod->offs == global_desktop || nod->offs == Cursor::global_cursor) continue;
					auto nod_frm = static_cast<::uni::Witch::Form*>(nod->offs);
					if (!nod_frm->is_dock) {
						top_form = nod_frm;
						break;
					}
				}
			}

			stduint written_count = 0;
			for (stduint i = 0; i < proc_count && written_count < max_count; i++) {
				ProcessBlock* pb = ProcessBlock::AcquireActiveByPID(pids[i]);
				if (!pb) continue;
				auto pforms = pb->pforms.Lock();
				for (stduint j = 0; j < pforms->Count() && written_count < max_count; j++) {
					SheetTrait* st = (*pforms)[j];
					if (!st) continue;
					auto pfrm = static_cast<::uni::Witch::Form*>(st);

					WindowInfo win_info = {};
					win_info.pid = pb->pid;
					win_info.form_id = j;
					win_info.state = (uint8)pfrm->state;
					win_info.is_top = (pfrm == top_form) ? 1 : 0;
					win_info.x = pfrm->sheet_area.x;
					win_info.y = pfrm->sheet_area.y;
					win_info.width = pfrm->sheet_area.width;
					win_info.height = pfrm->sheet_area.height;
					if (!pfrm->is_dock) {
						if (pfrm->Title.reference() && pfrm->Title.reference()[0] != '\0') {
							StrCopyN(win_info.title, pfrm->Title.reference(), sizeof(win_info.title) - 1);
							win_info.title[sizeof(win_info.title) - 1] = '\0';
						} else {
							StrCopyN(win_info.title, "Untitled", sizeof(win_info.title) - 1);
							win_info.title[sizeof(win_info.title) - 1] = '\0';
						}
					} else {
						win_info.title[0] = '\0';
					}

					MccaMemCopyP(
						usr_buf + written_count, safe_pb, false,
						&win_info, NULL, true,
						sizeof(WindowInfo));
					written_count++;
				}
				ProcessBlock::Release(pb);
			}

			if (usr_out_count) {
				MccaMemCopyP(
					usr_out_count, safe_pb, false,
					&written_count, NULL, true,
					sizeof(stduint));
			}
			ret = 0;
			syssend_async(sig_src, (void*)&ret, sizeof(ret));
			break;
		}
		case GraphicMsg::FCLEANPROC:
		{
			auto data = (FMT_ConsoleMsg_FCLEANPROC*)to_args;
			ProcessBlock* target_pb = (ProcessBlock*)data->process_block;
			ret = target_pb ? 0 : (stduint)-1;
			if (target_pb) {
				QueueGuiCleanupForProcess(target_pb);
				ProcessBlock::Release(target_pb);
			}
			break;
		}
		case GraphicMsg::VCON_CREATE:
		{
			// to_args: [x, y, w, h] - rectangle for the new vconsole
			Rectangle rect(Point(to_args[0], to_args[1]), Size2(to_args[2], to_args[3]));
			auto result = Consman::CreateVconsole(rect, "Terminal");
			syssend_async(sig_src, &result, sizeof(result));
			break;
		}
		case GraphicMsg::VCON_REMOVE:
		{
			// to_args[0] = Dnode* cast to stduint
			Dnode* nod = (Dnode*)to_args[0];
			Consman::RemoveVconsole(nod);
			ret = 0;
			syssend_async(sig_src, (void*)&ret, sizeof(ret));
			break;
		}
		case GraphicMsg::DRV_ATTACH:
			#if (_MCCA & 0xFF00) == 0x8600
			ret = GraphicMsg_DRV_ATTACH((FMT_GraphicMsg_DRV_ATTACH*)to_args[0], safe_pb, sig_src);
			#else
			// The driver protocol publishes PCI framebuffer apertures, which only the x86 boards have
			ret = (stduint)-1;
			#endif
			syssend_async(sig_src, (void*)&ret, sizeof(ret));
			break;
		case GraphicMsg::DRV_DETACH:
		case GraphicMsg::DRV_SETMODE:
		case GraphicMsg::DRV_FLUSH:
			ret = (stduint)-1;
			syssend_async(sig_src, (void*)&ret, sizeof(ret));
			break;
		case GraphicMsg::HOST_SET_RESOLUTION:
			#if (_MCCA & 0xFF00) == 0x8600
			ret = GraphicMsg_HOST_SET_RESOLUTION(sig_src,
				uint32(to_args[0]), uint32(to_args[1]));
			#else
			ret = (stduint)-1;
			#endif
			syssend_async(sig_src, (void*)&ret, sizeof(ret));
			break;
		case GraphicMsg::SET_WALLPAPER:
		{
			// to_args: [usrp_buffer, width, height]
			void* usr_buf = (void*)to_args[0];
			uint32 w = (uint32)to_args[1];
			uint32 h = (uint32)to_args[2];
			if (usr_buf && w > 0 && h > 0 && global_desktop && global_desktop->sheet_buffer) {
				stduint screen_w = global_desktop->sheet_area.width;
				stduint screen_h = global_desktop->sheet_area.height;
				stduint offset_x = (screen_w > w) ? (screen_w - w) / 2 : 0;
				stduint offset_y = (screen_h > h) ? (screen_h - h) / 2 : 0;
				stduint draw_w = (w < screen_w - offset_x) ? w : (screen_w - offset_x);
				stduint draw_h = (h < screen_h - offset_y) ? h : (screen_h - offset_y);

				#if defined(_MCU_STM32H7x) && !CONFIG_ENABLE_MMU
				// Validate all row/address arithmetic before borrowing the caller's image for DMA.
				if (!screen_w || !screen_h || w > ~stduint(0) / sizeof(Color) || screen_w > ~stduint(0) / sizeof(Color) ||
					h > ~stduint(0) / (stduint(w) * sizeof(Color)) || screen_h > ~stduint(0) / (screen_w * sizeof(Color)) ||
					stduint(usr_buf) > ~stduint(0) - stduint(w) * h * sizeof(Color) ||
					stduint(global_desktop->sheet_buffer) > ~stduint(0) - screen_w * screen_h * sizeof(Color)) {
					ret = (stduint)-1;
					syssend_async(sig_src, (void*)&ret, sizeof(ret));
					break;
				}
				auto* runtime = GraphicGetScreenProcess(global_desktop, uni::GraphicProcessCapability::Blit);
				auto* fill_runtime = GraphicGetScreenProcess(global_desktop, uni::GraphicProcessCapability::Fill);
				#endif

				// 1. Fill background with classic color
				#if defined(_MCU_STM32H7x) && !CONFIG_ENABLE_MMU
				{
					uni::UniquePtr<GraphicFillWork> work;
					if (fill_runtime && screen_w >= 16) work.reset(new (std::nothrow_t{}) GraphicFillWork);
					if (work) {
						const Color background = global_desktop->GetBackgroundColor();
						for0(y, screen_h) {
							Color* row = global_desktop->sheet_buffer + y * screen_w;
							bool filled = false;
							if (fill_runtime) {
								const auto status = GraphicFillRow(*fill_runtime, *work, row, screen_w, background);
								filled = status == uni::GraphicProcessStatus::Success;
								if (!filled && status != uni::GraphicProcessStatus::Unsupported) {
									fill_runtime = nullptr;
									runtime = nullptr;
								}
							}
							if (!filled) for0(x, screen_w) row[x] = background;
						}
					} else global_desktop->doshow(nullptr);
				}
				#else
				global_desktop->doshow(nullptr);
				#endif

				#if defined(_MCU_STM32H7x) && !CONFIG_ENABLE_MMU
				uni::UniquePtr<GraphicFupdBlitWork> blit_work;
				const stduint source_address = stduint(usr_buf);
				const stduint source_bytes = stduint(w) * h * sizeof(Color);
				const stduint destination_address = stduint(global_desktop->sheet_buffer);
				const stduint destination_bytes = screen_w * screen_h * sizeof(Color);
				const auto& image = safe_pb->load_slices[0];
				// The IPC process reference holds this flat image/heap until the synchronous copies have finished.
				if (runtime && draw_w >= 16 && source_address >= image.address && source_address - image.address <= image.length &&
					source_bytes <= image.length - (source_address - image.address) &&
					(source_address + source_bytes <= destination_address || destination_address + destination_bytes <= source_address))
					blit_work.reset(new (std::nothrow_t{}) GraphicFupdBlitWork);
				#endif

				// 2. Stream copy row by row directly from user-space without dynamic heap allocation
				for0(y, draw_h) {
					Color* dst_row = global_desktop->sheet_buffer + (offset_y + y) * screen_w + offset_x;
					const void* src_row_usr = (const byte*)usr_buf + y * w * sizeof(Color);
					bool copied = false;
					#if defined(_MCU_STM32H7x) && !CONFIG_ENABLE_MMU
					if (runtime && blit_work) {
						const auto status = GraphicFupdCopyRow(*runtime, *blit_work, dst_row, (const Color*)src_row_usr, draw_w);
						copied = status == uni::GraphicProcessStatus::Success;
						if (!copied && status != uni::GraphicProcessStatus::Unsupported) runtime = nullptr;
					}
					#endif
					if (!copied) {
						MccaMemCopyP(
							dst_row, NULL, true,
							(void*)src_row_usr, safe_pb, false,
							draw_w * sizeof(Color));
					}
				}

				// 3. Mark dirty and update
				global_layman.Lock()->Update(global_desktop, global_desktop->sheet_area);
				ret = 0;
			} else {
				ret = (stduint)-1;
			}
			syssend_async(sig_src, (void*)&ret, sizeof(ret));
			break;
		}
		case GraphicMsg::NEW_TERM:
		{
			ProcessBlock* shell_p = Taskman::Create((void*)&serv_shell_process, RING_M);
			if (shell_p) {
				shell_p->main_thread->name.reset(StrHeap("shell"));
				ploginfo("Create new shell-form: pid%u", shell_p->pid);
				ret = shell_p->pid;
			} else {
				ret = (stduint)-1;
			}
			syssend_async(sig_src, (void*)&ret, sizeof(ret));
			break;
		}
		case GraphicMsg::APPLY_TRUETYPE:
			#if _GUI_FREETYPE
			if (sig_src != Task_FileSys) {
				plogwarn("[Graphic] rejected FreeType application source=%u", sig_src);
				break;
			}
			{
				extern uni::FontEngine* global_ft_engine;
				if (global_ft_engine && global_vcon0) {
					global_vcon0->setFontEngine(global_ft_engine);
					global_vcon0->Clear();
					ploginfo("[Graphic] FreeType font engine applied");
				}
			}
			#endif
			break;
		default:
			plogerro("%s Unknown GraphicMsg type: %d", __FUNCIDEN__, sig_type);
			break;
		}
		#endif // _GUI_ENABLE

		ProcessBlock::Release(safe_pb);

		// Handle blocked form message requests
		#if _GUI_ENABLE
		{
			MutexLocal waiters_guard(&console_waiters_mutex);
			for (stduint i = 0; i < blocked_form_msgs.Count(); i++) {
				auto& b = blocked_form_msgs[i];
				ProcessBlock* pb = ProcessBlock::AcquireActive(b.sig_src);
				if (!pb) {
					blocked_form_msgs.Remove(i--);
					continue;
				}
				SheetTrait* pfrm = ProcFormsGet(pb, b.pform_id);
				if (!pfrm) {
					ProcessBlock::Release(pb);
					blocked_form_msgs.Remove(i--);
					continue;
				}
				auto pf = static_cast<::uni::Witch::Form*>(pfrm);
				if (pf->msg_queue.Count()) {
					SheetMessage msg;
					pf->msg_queue.Dequeue(msg);
					MccaMemCopyP(
						b.usr_msg_ptr, pb, false,
						&msg, NULL, true,
						sizeof(msg));

					stduint val = 1;
					stduint target_sig_src = b.sig_src;
					blocked_form_msgs.Remove(i--);
					syssend_async(target_sig_src, &val, byteof(val));
				}
				ProcessBlock::Release(pb);
			}
			RefreshConsoleBlockedStateUnlocked();
		}
		#endif
	}
	#else
	loop {
		Taskman::Schedule(true);
		Taskman::Halt();
	}
	#endif

	#endif
}

// ---- ---- ---- ---- . ---- ---- ---- ----

// Double Buffer
#if (_MCCA & 0xFF00) == 0x8600
void Consman::enable_2buffer() {
	// Double Buffer
	//{} put off
	#if _GUI_DOUBLE_BUFFER
	// Pre-calculate size and allocate without lock, since mem.allocate can log to screen and trigger SafeLaymanUpdate!
	stduint vcon0_size = 0;
	{
		auto layman = global_layman.Lock();
		vcon0_size = layman->window.getArea();
	}
	Color* new_buffer = new Color[vcon0_size];
	
	if (!new_buffer) {
		plogerro("Failed to allocate back buffer for Layman");
	} else {
		// Clear buffer outside the lock to avoid spinlock timeouts
		for0(i, vcon0_size) {
			new_buffer[i] = Color::Black;
		}
		auto layman = global_layman.Lock();
		if (layman->sheet_buffer) delete[] layman->sheet_buffer;
		layman->sheet_buffer = new_buffer;
		layman->sheet_area = layman->window;
		
		// Redirect global_layman's VCI to point to our back-buffer
		Consman::real_pvci = layman->pvci;
		// Allocate a static VCI for the back-buffer
		static byte _BUF_VCI[sizeof(VideoControlInterfaceMARGB8888)];
		VideoControlInterfaceMARGB8888* back_vci = new (_BUF_VCI) VideoControlInterfaceMARGB8888(layman->sheet_buffer, layman->window.getSize());
		layman->pvci = back_vci;
	}
	Consman::enable_dubuffer = true;
	#endif
}
void RenderFrameFlush() {
	if (Consman::ento_gui) {
		static uint64 last_timer_check = 0;
		if (tick - last_timer_check >= 10) { // Limit to 100ms interval
			if (!has_pending_timer) {
				has_pending_timer = true;
				last_timer_check = tick;
				SysMessage msg;
				msg.type = SysMessage::RUPT_TIMER;
				message_queue_conv.Lock()->Enqueue(msg);
			}
		}
	}
	if (!Consman::enable_dubuffer) return;
	
	bool is_dirty = false;
	{
		auto layman = global_layman.unsafe_ptr(); // Use unsafe_ptr in interrupt handler
		if (Consman::ento_gui && layman->pvci && layman->is_dirty) {
			is_dirty = true;
		}
	}
	if (is_dirty) {
		static uint64 last_flush_time = 0;
		if (tick - last_flush_time >= 5) { // 100 FPS target (10ms)
			SysMessage msg;
			msg.type = SysMessage::RUPT_FLUSH;
			{
				auto layman = global_layman.Lock();
				layman->is_dirty = false;
				stdsint x = layman->dirty_area.x;
				stdsint y = layman->dirty_area.y;
				stdsint w = layman->dirty_area.width;
				stdsint h = layman->dirty_area.height;

				if (x < 0) { w += x; x = 0; }
				if (y < 0) { h += y; y = 0; }

				stdsint max_w = layman->window.width - x;
				stdsint max_h = layman->window.height - y;

				if (w > max_w) w = max_w;
				if (h > max_h) h = max_h;

				if (w < 0) w = 0;
				if (h < 0) h = 0;

				msg.args.rect.x = x;
				msg.args.rect.y = y;
				msg.args.rect.w = w;
				msg.args.rect.h = h;
				layman->dirty_area = {};
			}
			message_queue_conv.Lock()->Enqueue(msg);

			last_flush_time = tick;
		}
	}
}
#endif
