// ASCII CPP-ISO11 TAB4 LF
// ModuTitle: [Device] LCD with LTDC (RGB panel + hardware layers)
// Copyright: Dosconio Mecocoa, BSD 3-Clause License
#include "../../include/mecocoa.hpp"

#if defined(_MPU_STM32MP13) || defined(_MCU_STM32H7x)
#if defined(_MPU_STM32MP13)
#include <cpp/MCU/ST/STM32MP13>
#include <c/proctrl/ARM/cortex_a7.h>
#else
#include <c/prochip/CortexM7.h>
#include <cpp/MCU/ST/STM32H7>
#include <cpp/Device/NVIC>
#endif
#include <cpp/System/Render.hpp>
#include <c/data.h>
#include "../touch/touch-gtxxx.hpp"
#include "../../depends/desktop.hpp"
#include <cpp/Device/LTDC>

#if defined(_MPU_STM32MP13)
extern "C" void register_interrupt_handler(stduint irq_id, Handler_t handler);
#endif

#if __has_include("unicfg.hpp")
#include "unicfg.hpp"
#else
#error "BoardConfig is not defined"
#endif

_ESYM_C void R_LTDC_INIT();

__attribute__((section(".init.rmod")))
extern const RMOD_LIST RMOD_LIST_LTDC{
	R_LTDC_INIT,
	"LTDC",
	{}
};

namespace {
	bool InitializeLcdController() {
		if (!BoardConfig::Ltdc::Panel::Width || !BoardConfig::Ltdc::Panel::Height ||
			!ConfigDeviceGPIN(uni::QrsDeviceList::LTDC) ||
			!ConfigDeviceClock(uni::QrsDeviceList::LTDC)) return false;
		#if defined(_MPU_STM32MP13)
		uni::LTDC.HSPolarity = BoardConfig::Ltdc::Panel::HSPolarity;
		uni::LTDC.VSPolarity = BoardConfig::Ltdc::Panel::VSPolarity;
		uni::LTDC.DEPolarity = BoardConfig::Ltdc::Panel::DEPolarity;
		uni::LTDC.PCPolarity = BoardConfig::Ltdc::Panel::PCPolarity;
		#endif
		auto& horizontal = uni::LTDC.refHorizontal();
		horizontal.active_len = BoardConfig::Ltdc::Panel::Width;
		horizontal.back_porch = BoardConfig::Ltdc::Panel::HorizontalBackPorch;
		horizontal.front_porch = BoardConfig::Ltdc::Panel::HorizontalFrontPorch;
		horizontal.sync_len = BoardConfig::Ltdc::Panel::HorizontalSyncLength;
		auto& vertical = uni::LTDC.refVertical();
		vertical.active_len = BoardConfig::Ltdc::Panel::Height;
		vertical.back_porch = BoardConfig::Ltdc::Panel::VerticalBackPorch;
		vertical.front_porch = BoardConfig::Ltdc::Panel::VerticalFrontPorch;
		vertical.sync_len = BoardConfig::Ltdc::Panel::VerticalSyncLength;
		#if defined(_MPU_STM32MP13)
		if (uni::LTDC.getFrequency() != BoardConfig::Ltdc::PixelClockHz) return false;
		#endif
		return uni::LTDC.setMode(uni::Color(BoardConfig::Ltdc::Panel::BackgroundArgb));
	}
}

#endif
#if defined(_MPU_STM32MP13) || defined(_MCU_STM32H7x)
extern byte _BUF_cursor[byteof(Cursor)];

namespace {
	constexpr stduint PixelBytes(uni::PixelFormat format) {
		return format == uni::PixelFormat::ARGB8888 ? 4 : format == uni::PixelFormat::RGB565 ? 2 : 0;
	}
	constexpr stduint AlignUp(stduint value, stduint alignment) {
		return (value + alignment - 1) & ~(alignment - 1);
	}
	#if defined(_MPU_STM32MP13)
	constexpr stduint kFramebufferBase = BoardConfig::Ltdc::Layer::FrameBufferBase;
	constexpr uni::PixelFormat kFramebufferFormat = BoardConfig::Ltdc::Layer::Format;
	#else
	constexpr stduint kFramebufferBase = 0xC0000000;
	constexpr uni::PixelFormat kFramebufferFormat = uni::PixelFormat::RGB565;
	#endif
	constexpr stduint kFramebufferPitch = BoardConfig::Ltdc::Panel::Width * PixelBytes(kFramebufferFormat);
	constexpr stduint kFramebufferBytes = kFramebufferPitch * BoardConfig::Ltdc::Panel::Height;
	constexpr stduint kOverlayBase = AlignUp(kFramebufferBase + kFramebufferBytes, 0x1000);
	constexpr stduint kOverlayBytes = 2048;
	constexpr stduint kOverlayReserveEnd = kOverlayBase + kOverlayBytes * 2;
	constexpr stduint kOverlayWidth = 16, kOverlayHeight = 32, kOverlayPitch = 64;
	constexpr stduint kLcdLineLengthBias = 7;// RM0433 LTDC_LxCFBLR: CFBLL is visible line bytes + 7.
	static_assert(sizeof(uni::Color) == 4, "ARGB8888 requires four-byte Color pixels");
	static_assert((kOverlayBase & 31) == 0 && (kOverlayPitch & 31) == 0, "Overlay alignment changed");
	static_assert(kOverlayPitch == kOverlayWidth * 4 && kOverlayPitch * kOverlayHeight == kOverlayBytes,
		"Overlay dimensions exceed the front buffer");
	static_assert(kOverlayBase >= kFramebufferBase + kFramebufferBytes &&
		kOverlayBase + kOverlayBytes * 2 == kOverlayReserveEnd, "Overlay overlaps the framebuffer");

	// Keep the image descriptors off the Graphic thread's stack and reuse them under the GPU mutex.
	struct LcdFlushWork {
		uni::GraphicImageView source;
		uni::GraphicImageView destination;
		uni::GraphicProcessRequest request{uni::GraphicBlitRequest{}};
	};
	uni::UniquePtr<LcdFlushWork> lcd_flush_work;
	bool lcd_acceleration_reported = false;

	class LcdLayerSurface : public uni::VideoControlInterface {
		stduint address_ = 0, bytes_ = 0, pitch_ = 0;
		uni::Size2 size_;
		uni::PixelFormat format_ = uni::PixelFormat::RGB565;
		mutable uni::Point cursor_;
	public:
		bool Configure(stduint address, stduint bytes, stduint pitch, uni::Size2 size, uni::PixelFormat format) {
			const stduint pixel_bytes = format == uni::PixelFormat::ARGB8888 ? 4 : format == uni::PixelFormat::RGB565 ? 2 : 0;
			if (!pixel_bytes || !address || !pitch || !size.x || !size.y || address % pixel_bytes || pitch % pixel_bytes ||
				size.x > pitch / pixel_bytes || size.y > bytes / pitch || bytes > ~stduint(0) - address) return false;
			address_ = address; bytes_ = bytes; pitch_ = pitch; size_ = size; format_ = format;
			return true;
		}
		void SetCursor(const uni::Point& position) const override { cursor_ = position; }
		uni::Point GetCursor() const override { return cursor_; }
		void DrawPoint(const uni::Point& position, uni::Color color) const override {
			if (!bytes_ || position.x >= size_.x || position.y >= size_.y) return;
			const stduint row = address_ + position.y * pitch_;
			if (format_ == uni::PixelFormat::ARGB8888) ((volatile uint32*)row)[position.x] = uint32(color);
			else ((volatile uint16*)row)[position.x] = color.ToRGB565();
		}
		uni::Color GetColor(uni::Point position) const override {
			if (!bytes_ || position.x >= size_.x || position.y >= size_.y) return uni::Color(0);
			const stduint row = address_ + position.y * pitch_;
			if (format_ == uni::PixelFormat::ARGB8888) return uni::Color(((volatile uint32*)row)[position.x]);
			const uint16 pixel = ((volatile uint16*)row)[position.x];
			const uint32 r = (pixel >> 11) & 31, g = (pixel >> 5) & 63, b = pixel & 31;
			return uni::Color(0xFF000000u | (((r << 3) | (r >> 2)) << 16) | (((g << 2) | (g >> 4)) << 8) | (b << 3) | (b >> 2));
		}
		void DrawRectangle(const uni::Rectangle& rect) const override {
			if (!rect.width || !rect.height) return;
			const stdsint left = stdsint(rect.x), top = stdsint(rect.y);
			const stduint skip_x = left < 0 ? stduint(0) - rect.x : 0;
			const stduint skip_y = top < 0 ? stduint(0) - rect.y : 0;
			if (skip_x >= rect.width || skip_y >= rect.height) return;
			const stduint x0 = left < 0 ? 0 : rect.x, y0 = top < 0 ? 0 : rect.y;
			if (x0 >= size_.x || y0 >= size_.y) return;
			const stduint width = minof(rect.width - skip_x, size_.x - x0);
			const stduint height = minof(rect.height - skip_y, size_.y - y0);
			for0(y, height) for0(x, width) {
				if (rect.filled || x + skip_x == 0 || x + skip_x == rect.width - 1 || y + skip_y == 0 || y + skip_y == rect.height - 1)
					DrawPoint(uni::Point(x0 + x, y0 + y), rect.color);
			}
		}
		// Block sources are full-surface images, matching VideoControlInterfaceMARGB8888 callers.
		void DrawPoints(const uni::Rectangle& rect, const uni::Color* source) const override {
			if (!source || rect.x >= size_.x || rect.y >= size_.y) return;
			const stduint width = minof(rect.width, size_.x - rect.x), height = minof(rect.height, size_.y - rect.y);
			for0(y, height) for0(x, width)
				DrawPoint(uni::Point(rect.x + x, rect.y + y), source[(rect.y + y) * size_.x + rect.x + x]);
		}
		void DrawFont(const uni::Point& position, const uni::DisplayFont& font, const uni::String& text) const override {
			const char* source = text.reference();
			if (!source) return;
			if (stdsint(position.y) >= stdsint(size_.y) || (stdsint(position.y) < 0 && stduint(0) - position.y >= 16)) return;
			stduint x = position.x;
			while (*source) {
				if (stdsint(x) >= stdsint(size_.x)) break;
				const byte character = byte(*source++);
				const byte glyph = character >= 32 && character <= 126 ? character - 32 : '?' - 32;
				const auto* bits = (const uint16*)&_BITFONT_ASCII_16x8[glyph];
				for0(col, 8) for0(row, 16) if (bits[col] & (1u << row))
					DrawPoint(uni::Point(x + col, position.y + (row ^ 7)), font.forecolor);
				x += 8;
			}
		}
		void Clear(uni::Color color) const { DrawRectangle(uni::Rectangle(uni::Point(0, 0), size_, color)); }
	};

	// This slice transfers one Sheet verbatim; multi-Sheet alpha composition is handled separately.
	class LcdSheetLayerManager : public LayerManager2 {
	public:
		LcdSheetLayerManager(uni::VideoControlInterface* surface, const uni::Rectangle& area) : LayerManager2(surface, area) {}
		void Update(uni::SheetTrait* who, const uni::Rectangle& rect) override {
			if (!pvci || subf != subl) {
				plogerro("[LTDC] single-Sheet layer cannot compose multiple Sheets");
				return;
			}
			auto* sheet = subf ? static_cast<uni::SheetTrait*>(subf->offs) : nullptr;
			const stduint origin_x = who ? who->sheet_area.x : 0, origin_y = who ? who->sheet_area.y : 0;
			const stdsint left = stdsint(origin_x + rect.x), top = stdsint(origin_y + rect.y);
			const stduint skip_x = left < 0 ? stduint(0) - stduint(left) : 0;
			const stduint skip_y = top < 0 ? stduint(0) - stduint(top) : 0;
			if (skip_x >= rect.width || skip_y >= rect.height) return;
			const stduint x0 = left < 0 ? 0 : stduint(left), y0 = top < 0 ? 0 : stduint(top);
			if (x0 >= window.width || y0 >= window.height) return;
			const stduint width = minof(rect.width - skip_x, window.width - x0);
			const stduint height = minof(rect.height - skip_y, window.height - y0);
			for0(y, height) for0(x, width) {
				const uni::Point position(x0 + x, y0 + y);
				uni::Color color(0);
				if (sheet && sheet->sheet_area.ifContain(position)) {
					const auto local = position - sheet->sheet_area.getVertex();
					color = sheet->sheet_buffer ? sheet->sheet_buffer[local.y * sheet->sheet_area.width + local.x] : sheet->getPoint(local);
				}
				pvci->DrawPoint(position, color);
			}
			__DSB();
			is_dirty = false;
			dirty_area = {};
		}
	};
}

struct LcdLayerSlot : GraphicLayer {
	uni::LTDC_LAYER_t* hw = nullptr;
	LcdLayerSurface pixels;
	uni::UniquePtr<LayerManager2> owned_manager;
	bool configured = false;
	uni::Rectangle submitted_window, scanned_window;
	bool placement_dirty = false, reload_pending = false;
};

namespace {
	bool lcd_vblank_enabled = false;
	volatile bool lcd_reload_complete = false;

	void LcdReloadComplete() { lcd_reload_complete = true; }

	void ReloadLcd(bool vertical) {
		#if defined(_MCU_STM32H7x)
		uni::LTDC.Reload(vertical ? uni::LTDCReload::VerticalBlank : uni::LTDCReload::Immediate);
		#else
		uni::LTDC[uni::LTDCReg::SRCR] = vertical ? 2u : 1u;
		#endif
	}

	#if defined(_MPU_STM32MP13)
	void LcdInterruptHandler() {
		const stduint status = uni::LTDC[uni::LTDCReg::ISR];
		const stduint enabled = uni::LTDC[uni::LTDCReg::IER];
		if ((status & (1u << 3)) && (enabled & (1u << 3))) {
			uni::LTDC[uni::LTDCReg::IER].rstof(3);
			uni::LTDC[uni::LTDCReg::ICR] = 1u << 3;
			LcdReloadComplete();
		}
		const stduint errors = status & enabled & ((1u << 1) | (1u << 2));
		if (errors) uni::LTDC[uni::LTDCReg::ICR] = errors;
	}
	#endif

	void WriteLcdPlacement(LcdLayerSlot& slot, const uni::Rectangle& window) {
		// RM0433 LTDC: window endpoints include BPCR; CFBP is the allocated row stride.
		const stduint bpcr = uni::LTDC[uni::LTDCReg::BPCR];
		const stduint hbp = (bpcr >> 16) & 0xFFFu, vbp = bpcr & 0xFFFu;
		(*slot.hw)[uni::LTDCLayerReg::WHPCR] = ((window.x + window.width + hbp) << 16) | (window.x + hbp + 1);
		(*slot.hw)[uni::LTDCLayerReg::WVPCR] = ((window.y + window.height + vbp) << 16) | (window.y + vbp + 1);
		(*slot.hw)[uni::LTDCLayerReg::CFBAR] = slot.address;
		(*slot.hw)[uni::LTDCLayerReg::CFBLR] = (slot.pitch << 16) | (window.width * 4 + kLcdLineLengthBias);
		(*slot.hw)[uni::LTDCLayerReg::CFBLNR] = window.height;
		(*slot.hw)[uni::LTDCLayerReg::CR].setof(0, true);
	}

	// The Graphic thread holds global_layman; the ISR only publishes completion.
	void ServiceLcdPlacement(LcdLayerSlot& slot) {
		const bool restore_interrupts = IC.TryMaskInterrupt();
		if (slot.reload_pending && lcd_reload_complete) {
			slot.scanned_window = slot.submitted_window;
			slot.reload_pending = false;
			lcd_reload_complete = false;
		}
		// Never modify shadow registers while an earlier reload can still latch them.
		if (!slot.reload_pending && slot.placement_dirty && !(stduint(uni::LTDC[uni::LTDCReg::SRCR]) & 3u)) {
			slot.submitted_window = slot.window;
			slot.placement_dirty = false;
			WriteLcdPlacement(slot, slot.submitted_window);
			uni::LTDC[uni::LTDCReg::ICR] = 1u << 3;// RM0433: CRRIF clears an old reload completion.
			lcd_reload_complete = false;
			slot.reload_pending = true;
			uni::LTDC[uni::LTDCReg::IER].setof(3);// RRIE is disabled by the shared IRQ handler after completion.
			__DSB();
			ReloadLcd(true);
		}
		if (restore_interrupts) IC.enInterrupt(true);
	}

	bool PlaceLcdLayer(GraphicLayer& generic, const uni::Point& position) {
		auto& slot = static_cast<LcdLayerSlot&>(generic);
		if (!slot.screen || !slot.hw || !slot.manager || !slot.address || !slot.pitch ||
			slot.manager->window.width > slot.capacity.x || slot.manager->window.height > slot.capacity.y) return false;
		const auto screen = slot.screen->GetFramebuffer().screen_size;
		if (position.x >= screen.x || position.y >= screen.y) return false;
		const stduint width = minof(slot.manager->window.width, screen.x - position.x);
		const stduint height = minof(slot.manager->window.height, screen.y - position.y);
		if (!width || !height) return false;
		const uni::Rectangle window(position, uni::Size2(width, height));
		if (!slot.configured) {
			uni::LTDC_LAYER_t::LayerPara para{};
			uni::LTDC_LAYER_t::layer_param_refer(&para);
			para.roleaddr = (pureptr_t)slot.address;
			para.image_size = slot.capacity;
			para.window = window;
			para.pixel_format = slot.format;
			para.backcolor = uni::Color(0xFF000000u);
			para.factor1_mode = para.factor2_mode = true;
			if (!slot.hw->setMode(para)) return false;
			slot.configured = true;
		}
		// window is the latest logical position, independent of the last scanned frame.
		slot.window = window;
		slot.enabled = true;
		if (lcd_vblank_enabled) {
			slot.placement_dirty = true;
			ServiceLcdPlacement(slot);
		}
		else {
			WriteLcdPlacement(slot, window);
			__DSB();
			ReloadLcd(false);
			slot.submitted_window = slot.scanned_window = window;
		}
		return true;
	}

	void DisableLcdLayer(GraphicLayer& generic) {
		auto& slot = static_cast<LcdLayerSlot&>(generic);
		const bool restore_interrupts = IC.TryMaskInterrupt();
		// Detaching is synchronous so a software replacement cannot leave a second cursor visible.
		uni::LTDC[uni::LTDCReg::IER].rstof(3);
		if (slot.hw) {
			(*slot.hw)[uni::LTDCLayerReg::CR].setof(0, false);
			ReloadLcd(false);// IMR, without copying a pending VBR request.
			__DSB();
		}
		uni::LTDC[uni::LTDCReg::ICR] = 1u << 3;
		lcd_reload_complete = false;
		slot.reload_pending = slot.placement_dirty = false;
		slot.scanned_window = {};
		slot.enabled = false;
		if (restore_interrupts) IC.enInterrupt(true);
	}
}

class RgbLcdScreen : public uni::VideoDevice {
	uni::FramebufferInfo fb_info = {};
	LcdLayerSlot slots[2];
	uni::Dchain layers{ nullptr };// bottom to top, owned by this screen
	uni::TouchTrait* touch_device = nullptr;
public:
	void AttachTouchDevice(uni::TouchTrait* device) { touch_device = device; }
	uni::TouchTrait* GetTouchDevice() const { return touch_device; }
	uni::Dchain& GetLayers() { return layers; }
	bool Initialize(pureptr_t fb_addr) {
		if (layers.Root()) return fb_info.physical_range.address == _IMM(fb_addr);
		if (!fb_addr || !InitializeLcdController()) return false;
		auto& h = uni::LTDC.refHorizontal();
		auto& v = uni::LTDC.refVertical();
		uni::LTDC_LAYER_t::LayerPara para{};
		uni::LTDC_LAYER_t::layer_param_refer(&para);
		para.roleaddr = fb_addr;
		para.image_size = uni::Size2(h.active_len, v.active_len);
		para.window = uni::Rectangle(uni::Point(0, 0), para.image_size);
		para.pixel_format = kFramebufferFormat;
		#if defined(_MPU_STM32MP13)
		para.Alpha0 = BoardConfig::Ltdc::Layer::Alpha0;
		para.factor1_mode = BoardConfig::Ltdc::Layer::Factor1Mode;
		para.factor2_mode = BoardConfig::Ltdc::Layer::Factor2Mode;
		#endif
		if (!uni::LTDC[1].setMode(para)) return false;
		#if defined(_MCU_STM32H7x)
		// Override the shared F4/H7 setup with the H7 line-length encoding.
		uni::LTDC[1][uni::LTDCLayerReg::CFBLR] = ((stduint(h.active_len) * 2) << 16) | (h.active_len * 2 + kLcdLineLengthBias);
		#endif
		ReloadLcd(false);
		const stduint pixel_bytes = PixelBytes(kFramebufferFormat);
		fb_info.physical_range = uni::Slice{ (stduint)fb_addr, (stduint)h.active_len * v.active_len * pixel_bytes };
		fb_info.screen_size = para.image_size;
		fb_info.pitch = h.active_len * pixel_bytes;
		fb_info.bpp = pixel_bytes * 8;
		fb_info.format = kFramebufferFormat;
		if (fb_info.physical_range.address < kFramebufferBase || fb_info.physical_range.address >= kOverlayBase ||
			fb_info.physical_range.length > kOverlayBase - fb_info.physical_range.address) return false;
		auto& main = slots[0];
		main.screen = this; main.id = 0; main.hw = &uni::LTDC[1]; main.enabled = true; main.configured = true;
		main.address = fb_info.physical_range.address; main.bytes = fb_info.physical_range.length; main.pitch = fb_info.pitch;
		main.capacity = fb_info.screen_size; main.window = para.window; main.format = fb_info.format;
		if (!main.pixels.Configure(main.address, main.bytes, main.pitch, main.capacity, main.format)) return false;
		main.surface = &main.pixels;
		main.manager = global_layman.unsafe_ptr();
		auto& sprite = slots[1];
		sprite.screen = this; sprite.id = 1; sprite.hw = &uni::LTDC[2]; sprite.input_passthrough = true;
		sprite.address = kOverlayBase; sprite.bytes = kOverlayBytes; sprite.pitch = kOverlayPitch;
		sprite.capacity = uni::Size2(kOverlayWidth, kOverlayHeight); sprite.format = uni::PixelFormat::ARGB8888;
		sprite.surface = &sprite.pixels; sprite.Place = PlaceLcdLayer; sprite.Disable = DisableLcdLayer;
		DisableLcdLayer(sprite);
		if (!sprite.pixels.Configure(sprite.address, sprite.bytes, sprite.pitch, sprite.capacity, sprite.format)) return false;
		sprite.pixels.Clear(uni::Color(0));
		sprite.owned_manager.reset(new (std::nothrow_t{}) LcdSheetLayerManager(sprite.surface,
			uni::Rectangle(uni::Point(0, 0), sprite.capacity, uni::Color(0))));
		if (!sprite.owned_manager) return false;
		sprite.manager = sprite.owned_manager.get();
		if (!layers.Root()) {
			if (!layers.Append(static_cast<GraphicLayer*>(&main))) return false;
			if (!layers.Append(static_cast<GraphicLayer*>(&sprite))) {
				layers.Remove(layers.Root());
				return false;
			}
		}
		return true;
	}
	bool EnableCursorLayer(Cursor& cursor) {
		auto& slot = slots[1];
		if (!cursor.sheet_buffer || !slot.manager || cursor.sheet_area.width > slot.capacity.x || cursor.sheet_area.height > slot.capacity.y) return false;
		slot.manager->window = uni::Rectangle(uni::Point(0, 0), cursor.sheet_area.getSize(), uni::Color(0));
		slot.manager->sheet_area = slot.manager->window;
		if (!cursor.MoveToLayer(&slot)) return false;
		return true;
	}
	void EnableVBlank() {
		const bool restore_interrupts = IC.TryMaskInterrupt();
		uni::LTDC[uni::LTDCReg::IER].rstof(3);
		uni::LTDC[uni::LTDCReg::ICR] = 1u << 3;
		lcd_reload_complete = false;
		#if defined(_MCU_STM32H7x)
		uni::LTDC.ReloadEventCallback = LcdReloadComplete;
		uni::NVIC.setPriority(uni::IRQ_LTDC, 8);
		uni::NVIC.setAble(uni::IRQ_LTDC, true);
		#else
		register_interrupt_handler(IRQ_LTDC, LcdInterruptHandler);
		register_interrupt_handler(IRQ_LTDC_ER, LcdInterruptHandler);
		if (IRQ_SetPriority(IRQ_LTDC, 0x80) != 0 ||
			IRQ_Enable(IRQ_LTDC) != 0 ||
			IRQ_SetPriority(IRQ_LTDC_ER, 0x80) != 0 ||
			IRQ_Enable(IRQ_LTDC_ER) != 0) {
			plogerro("[LTDC] interrupt configuration failed");
		}
		#endif
		lcd_vblank_enabled = true;
		if (restore_interrupts) IC.enInterrupt(true);
	}
	bool HasPresentationWork() const {
		return lcd_reload_complete || (slots[1].placement_dirty && !slots[1].reload_pending);
	}
	void PumpPresentation() { ServiceLcdPlacement(slots[1]); }
	stduint LayerCount() const {
		stduint count = 0;
		for (auto* node = layers.Root(); node; node = node->next) if (static_cast<GraphicLayer*>(node->offs)->enabled) ++count;
		return count;
	}
	GraphicLayer* GetLayer(uint32 id) {
		for (auto* node = layers.Root(); node; node = node->next) {
			auto* layer = static_cast<GraphicLayer*>(node->offs);
			if (layer->id == id) return layer;
		}
		return nullptr;
	}
	const uni::FramebufferInfo& GetFramebuffer() const override { return fb_info; }
	void SetCursor(const uni::Point& disp) const override { slots[0].pixels.SetCursor(disp); }
	uni::Point GetCursor() const override { return slots[0].pixels.GetCursor(); }
	void DrawPoint(const uni::Point& disp, uni::Color color) const override { slots[0].pixels.DrawPoint(disp, color); }
	void DrawRectangle(const uni::Rectangle& rect) const override { slots[0].pixels.DrawRectangle(rect); }
	void DrawFont(const uni::Point& disp, const uni::DisplayFont& font, const uni::String& str) const override { slots[0].pixels.DrawFont(disp, font, str); }
	void DrawPoints(const uni::Rectangle& rect, const uni::Color* source) const override { slots[0].pixels.DrawPoints(rect, source); }
	uni::Color GetColor(uni::Point position) const override { return slots[0].pixels.GetColor(position); }
};

static RgbLcdScreen* rgb_lcd = nullptr;

uni::VideoDevice* RgbLcd_ScreenInit(pureptr_t fb_addr) {
	if (!rgb_lcd) rgb_lcd = new RgbLcdScreen;
	if (!rgb_lcd->Initialize(fb_addr)) return nullptr;
	return rgb_lcd;
}

stduint RgbLcd_LayerCount() { return rgb_lcd ? rgb_lcd->LayerCount() : 0; }

// Called by the Graphic service even after the final touch frame has been released.
void RgbLcd_PumpPresentation() {
	if (!rgb_lcd || !rgb_lcd->HasPresentationWork()) return;
	auto layman = global_layman.Lock();
	rgb_lcd->PumpPresentation();
}
bool RgbLcd_FlushAccelerated(const uni::Rectangle& rect, const uni::Color* source, const uni::Size2& source_size) {
#if defined(_MCU_STM32H7x)
	// Physical framebuffer addresses are CPU-visible only in the current no-MMU H7 configuration.
	if (CONFIG_ENABLE_MMU || !rgb_lcd || !source || Consman::current_video_device != rgb_lcd ||
		Consman::real_pvci != static_cast<uni::VideoControlInterface*>(rgb_lcd)) return false;
	const auto& fb = rgb_lcd->GetFramebuffer();
	if (fb.format != uni::PixelFormat::RGB565 || !source_size.x || !source_size.y ||
		source_size.x != fb.screen_size.x || source_size.y != fb.screen_size.y ||
		!rect.width || !rect.height || rect.x >= source_size.x || rect.y >= source_size.y) return false;
	if (source_size.x > ~stduint(0) / sizeof(uni::Color)) return false;
	const stduint source_pitch = source_size.x * sizeof(uni::Color);
	if (source_size.y > ~stduint(0) / source_pitch) return false;
	const stduint source_bytes = source_pitch * source_size.y;

	const auto* processors = Devsman::GetScreenGraphicProcesses(*rgb_lcd);
	DeviceGraphicProcessRuntime* runtime = nullptr;
	for (stduint i = 0; processors && i < processors->Count(); ++i) {
		auto* node = *static_cast<DeviceNode* const*>(processors->Locate(i));
		if (!node || (node->fields.rcc_state != DeviceRccState::Enabled && node->fields.rcc_state != DeviceRccState::NotApplicable)) continue;
		auto* candidate = Devsman::GetGraphicProcessRuntime(node);
		if (!candidate) continue;
		MutexLocal candidate_guard(&candidate->mutex);
		const auto capabilities = candidate->process.GetCapabilities();
		if (!uni::GraphicProcessHasCapability(capabilities.features,
			uni::GraphicProcessCapability::Blit | uni::GraphicProcessCapability::FormatConvert) ||
			uni::GraphicProcessHasCapability(capabilities.features, uni::GraphicProcessCapability::Async)) continue;
		runtime = candidate;
		break;
	}
	if (!runtime) return false;
	MutexLocal guard(&runtime->mutex);
	auto& process = runtime->process;
	const auto capabilities = process.GetCapabilities();
	if (!uni::GraphicProcessHasCapability(capabilities.features,
		uni::GraphicProcessCapability::Blit | uni::GraphicProcessCapability::FormatConvert) ||
		uni::GraphicProcessHasCapability(capabilities.features, uni::GraphicProcessCapability::Async)) return false;

	if (!lcd_flush_work) lcd_flush_work.reset(new (std::nothrow_t{}) LcdFlushWork);
	if (!lcd_flush_work) return false;
	auto& input = lcd_flush_work->source;
	input.buffer.address = source;
	input.buffer.size = source_bytes;
	input.size = source_size;
	input.format = uni::PixelFormat::ARGB8888;
	input.planes[0].pitch = source_pitch;
	input.planes[0].length = source_bytes;
	auto& output = lcd_flush_work->destination;
	output.buffer.address = reinterpret_cast<const void*>(fb.physical_range.address);
	output.buffer.size = fb.physical_range.length;
	output.buffer.access = uni::GraphicBufferAccess::ReadWrite;
	output.size = fb.screen_size;
	output.format = fb.format;
	output.planes[0].pitch = fb.pitch;
	output.planes[0].length = fb.physical_range.length;

	// Match LcdLayerSurface::DrawPoints: copy from the same coordinates and clip the right/bottom edges.
	auto& blit = lcd_flush_work->request.blit;
	blit.source = &input;
	blit.destination = &output;
	blit.source_rectangle = uni::Rectangle(rect.getVertex(), uni::Size2(
		minof(rect.width, source_size.x - rect.x), minof(rect.height, source_size.y - rect.y)));
	blit.destination_point = rect.getVertex();
	uni::GraphicProcessTicket ticket;
	if (process.Submit(lcd_flush_work->request, ticket) != uni::GraphicProcessStatus::Success) return false;

	uni::GraphicProcessCompletion completion;
	const auto queried = process.Query(ticket, completion);
	const bool terminal = completion.status == uni::GraphicProcessStatus::Success ||
		completion.status == uni::GraphicProcessStatus::Failed ||
		completion.status == uni::GraphicProcessStatus::Timeout ||
		completion.status == uni::GraphicProcessStatus::Cancelled;
	// A broken synchronous contract must not authorize CPU writes or reuse of an active source buffer.
	if (queried != uni::GraphicProcessStatus::Success || !terminal) {
		printlog(_LOG_FATAL, "[LTDC] DMA2D completion unconfirmed query=%u job=%u error=%08X",
			(unsigned)queried, (unsigned)completion.status, (unsigned)completion.device_error);
		IC.enInterrupt(false);
		for (;;) HALT();
	}
	const auto released = process.Release(ticket);
	if (completion.status != uni::GraphicProcessStatus::Success || released != uni::GraphicProcessStatus::Success) {
		plogwarn("[LTDC] DMA2D flush failed job=%u error=%08X release=%u; using CPU",
			(unsigned)completion.status, (unsigned)completion.device_error, (unsigned)released);
		return false;
	}
	if (!lcd_acceleration_reported) {
		lcd_acceleration_reported = true;
		ploginfo("[LTDC] DMA2D screen flush enabled");
	}
	return true;
#else
	(void)rect;
	(void)source;
	(void)source_size;
	return false;
#endif
}




namespace {
	bool rgb_lcd_initialized = false;
	ProcessBlock* rgb_lcd_process = nullptr;

	bool InitializeLcdDesktop(uni::VideoDevice* screen) {
		if (!screen) return false;
		sys_framebuffer = screen->GetFramebuffer();
		const Rectangle screen_window(uni::Point(0, 0), sys_framebuffer.screen_size, uni::Color::Black);
		if (!Consman::AdoptVideoDevice(screen)) return false;
		Cursor::global_cursor = new (_BUF_cursor)Cursor{ &global_layman.Lock()->getVCI() };
		Cursor::global_cursor->setSheet(*global_layman.Lock(), uni::Point(300, 200));
		auto desktop = new Desktop(Desktop::kDefaultBgColor);
		global_desktop = desktop;
		desktop->Initialize(*global_layman.Lock(), screen_window, Desktop::kDefaultBgColor);
		global_layman.Lock()->Append(desktop);
		{
			auto layman = global_layman.Lock();
			layman->AddDirty(screen_window);
			layman->is_dirty = true;
			layman->UpdateForce(nullptr, screen_window);
			if (Consman::real_pvci && layman->sheet_buffer) {
				Consman::real_pvci->DrawPoints(screen_window, layman->sheet_buffer);
			}
		}
		{
			auto layman = global_layman.Lock();
			if (!rgb_lcd->EnableCursorLayer(*Cursor::global_cursor))
				plogwarn("[LTDC] cursor layer unavailable; using the main layer");
		}
		__DSB();
		Consman::ento_gui = true;
		return true;
	}

	void ParkLcdThread() {
		stduint args[4] = {};
		for (;;) sysrecv(ANYPROC, args, sizeof(args));
	}

	void RgbLcdDeviceLoop() {
		ploginfo("[LTDC] device ready tid=%u", (unsigned)Taskman::CurrentTB()->tid);
		if constexpr (BoardConfig::Touch::Enabled) {
			if (auto touch = TouchGt1xx::Initialize(rgb_lcd->GetFramebuffer().screen_size)) {
				rgb_lcd->AttachTouchDevice(touch);
				auto* control = TouchGt1xx::GetControlBlock();
				if (Consman::RegisterTouchDevice(control)) {
					while (TouchGt1xx::Process()) {}
					Consman::UnregisterTouchDevice(control);
					while (Consman::IsTouchDeviceRegistered(control)) syscall(syscall_t::REST, 1, 2);
				}
				else plogerro("[TOUCH] cannot register the touch consumer");
				rgb_lcd->AttachTouchDevice(nullptr);
				TouchGt1xx::Shutdown();
			}
		}
		ParkLcdThread();
	}

	void StartLcdDeviceThread(void*, ...) {
		if (!rgb_lcd_initialized || rgb_lcd_process) return;
		// All RMOD devices have been registered before deferred callbacks are dispatched.
		if (auto* processor = Devsman::FindBoundNode("stm32-dma2d")) {
			if (Devsman::GetGraphicProcessRuntime(processor) && !Devsman::BindScreenGraphicProcess(*rgb_lcd, *processor))
				plogwarn("[LTDC] cannot bind the graphic processing device; using CPU");
		}
		auto process = Taskman::Create((void*)&RgbLcdDeviceLoop, RING_M, false);
		if (!process) {
			plogerro("[LTDC] cannot create device thread");
			return;
		}
		process->main_thread->name.reset(StrHeap("serv_ltdc"));
		rgb_lcd_process = process;
		Taskman::Append(process);
		Taskman::AppendThread(process->main_thread);
	}
}

void LTDC_LAYER_t::DrawFont(const Point& disp, const DisplayFont& font, const String& str) const {
	const char* p = str.reference();
	stduint x = disp.x, y = disp.y;
	Color fg = font.forecolor;
	while (*p) {
		char ch = *p++;
		if (ch < 32 || ch > 126) ch = '?';
		ch -= 0x20;
		const uint16* datptr = (const uint16*)&_BITFONT_ASCII_16x8[(byte)ch];
		for (byte col = 0; col < 8; col++) {
			uint16 dat = datptr[col];
			for (byte row = 0; row < 16; row++) {
				if (dat & _IMM1S(row)) DrawPoint(Point(x + col, y + (row ^ 0b111)), fg);
			}
		}
		x += 8;
	}
}

void R_LTDC_INIT() {
	if (rgb_lcd_initialized) return;
	// Complete display setup before Fileman and the other services can run.
	if (!InitializeLcdDesktop(RgbLcd_ScreenInit((pureptr_t)kFramebufferBase))) {
		plogerro("[LTDC] device initialization failed");
		return;
	}
	if (!Devsman::RegisterPlatformDevice("video-ltdc", "video-ltdc", static_cast<uni::VideoDevice*>(rgb_lcd))) {
		plogerro("[LTDC] cannot register the display device");
		return;
	}
	#if defined(_MPU_STM32MP13)
	uni::GPIO[BoardConfig::Ltdc::Backlight::Port][BoardConfig::Ltdc::Backlight::Pin] =
		BoardConfig::Ltdc::Backlight::ActiveHigh;
	#endif
	rgb_lcd->EnableVBlank();
	rgb_lcd_initialized = true;
	// Devsman dispatches this callback after the fixed service IDs have been allocated.
	if (!Systime::AppendDeferredCallback(1, 0, (_tocall_ft)StartLcdDeviceThread)) {
		plogerro("[LTDC] cannot append the device thread start action");
	}
}

#endif
