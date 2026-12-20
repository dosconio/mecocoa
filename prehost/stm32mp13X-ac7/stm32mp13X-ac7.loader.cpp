// UTF-8 CPP TAB4 CRLF
// @ArinaMgk

// init hardwares and load kernel to DDR from SD card
// stm32mp13X-ac7.loader <=> U-Boot SPL
// stm32mp13X-ac7        <=> U-Boot Body and Linux kernel
// [hardwares]
// - LTDC
// - SDMMC
// - DDR



#define BOARD_DETAIL "5DAE7" // STM32MP135-DAE7
#ifndef _STYLE_RUST
#define _STYLE_RUST
#endif
#include <cpp/MCU/ST/STM32MP13>
#include <cpp/string>
#include <c/driver/RCC/RCC-registers.hpp>
#include <c/format/filesys/FAT.h>
#include <cstddef>
#include "openedv-loader/metutor.h"
#include "boards/mp135-openedv/unicfg.hpp"

using namespace uni;

bool exist_ddr = true;
bool exist_cache = true;
extern bool useDDR;

static bool init_ddr();
static bool init();
extern VideoConsole VConsole;

void hand() { LED.Toggle(); }

namespace {
	constexpr stduint kSectorSize = 512;
	constexpr uint32 kDdrLoadBegin = BoardConfig::Ddr::Base + 0x01000000u;
	constexpr uint32 kDdrLoadEnd = BoardConfig::Ddr::Base + BoardConfig::Ddr::Size;
	// Keep temporary FAT allocations above the LTDC framebuffer and below the kernel image.
	constexpr stduint kLoaderHeapBegin = 0xC0800000u;
	constexpr stduint kLoaderHeapEnd = 0xC1000000u;
	constexpr char kKernelPath[] = "/KERNEL.stm32";
	alignas(32) byte mbr_sector[kSectorSize];
	alignas(32) byte fat_sector[kSectorSize];
	alignas(32) byte fat_table_sector[kSectorSize];
	alignas(32) byte image_header[kSectorSize];
	stduint loader_heap_cursor = kLoaderHeapBegin;

	stduint ReadLe32(const byte* source) {
		return stduint(source[0]) | (stduint(source[1]) << 8) |
			(stduint(source[2]) << 16) | (stduint(source[3]) << 24);
	}

	uint32 SumBytes(const byte* data, stduint size) {
		uint32 sum = 0;
		for (stduint i = 0; i < size; ++i) sum += data[i];
		return sum;
	}

	void* LoaderAllocate(size_t size, stduint alignment = alignof(std::max_align_t)) {
		if (!alignment || (alignment & (alignment - 1))) return nullptr;
		if (!size) size = 1;
		const stduint cursor = loader_heap_cursor;
		const stduint aligned = (cursor + alignment - 1) & ~(alignment - 1);
		if (aligned < cursor || aligned > kLoaderHeapEnd || size > kLoaderHeapEnd - aligned)
			return nullptr;
		loader_heap_cursor = aligned + size;
		return reinterpret_cast<void*>(aligned);
	}

	class MbrPartitionView : public StorageTrait {
		StorageTrait& disk;
		stduint first_sector;
		stduint sector_count;
	public:
		MbrPartitionView(StorageTrait& source, stduint start, stduint count)
			: disk(source), first_sector(start), sector_count(count) {
			Block_Size = source.Block_Size;
			readable = true;
			writable = false;
		}
		bool Read(stduint block, void* destination, stduint count = 1) override {
			if (!destination || block > sector_count || count > sector_count - block) return false;
			return disk.Read(first_sector + block, destination, count);
		}
		bool Write(stduint, const void*, stduint = 1) override { return false; }
		stduint getUnits() override { return sector_count; }
		int operator[](uint64) override { return -1; }
	};

	enum class KernelLoadResult : byte {
		Success,
		MbrRead,
		MbrInvalid,
		NoFatPartition,
		KernelNotFound,
		InvalidImage,
		ImageRead,
		Checksum,
	};

	bool IsFatPartition(byte type) {
		return type == 0x01 || type == 0x04 || type == 0x06 ||
			type == 0x0B || type == 0x0C || type == 0x0E;
	}

	KernelLoadResult LoadKernelFromFat(uint32& kernel_entry) {
		if (SDCard1.Block_Size != kSectorSize || !SDCard1.Read(0, mbr_sector))
			return KernelLoadResult::MbrRead;
		if (mbr_sector[510] != 0x55 || mbr_sector[511] != 0xAA) {
			return KernelLoadResult::MbrInvalid;
		}

		const stduint disk_sectors = SDCard1.getUnits();
		bool found_fat = false;
		for (stduint index = 0; index < 4; ++index) {
			const byte* entry = mbr_sector + 0x1BE + index * 16;
			const byte type = entry[4];
			if (!IsFatPartition(type)) continue;
			const stduint first = ReadLe32(entry + 8);
			const stduint sectors = ReadLe32(entry + 12);
			if (!first || !sectors || first >= disk_sectors || sectors > disk_sectors - first)
				continue;
			found_fat = true;

			MbrPartitionView partition(SDCard1, first, sectors);
			FilesysFAT filesystem(0, partition, fat_sector, fat_table_sector);
			if (!filesystem.loadfs()) continue;
			filesystem.allow_allocate = false;
			FAT_FileHandle file{};
			FilesysSearchArgs args{};
			args.handle_buffer = &file;
			void* handle = filesystem.search(kKernelPath, &args);
			if (!handle) continue;
			if (file.is_dir) return KernelLoadResult::InvalidImage;
			if (filesystem.readfl(handle, Slice64{0, kSectorSize}, image_header) != kSectorSize)
				return KernelLoadResult::ImageRead;
			VConsole.OutFormat("Magic: 0x%[32H] (0x324D5453)\r\n", ReadLe32(image_header));
			VConsole.OutFormat("Binln: 0x%[32H]\r\n", ReadLe32(image_header + 0x4C));
			VConsole.OutFormat("Entry: 0x%[32H]\r\n", ReadLe32(image_header + 0x50));

			const uint32_t file_size = file.size;
			if (file_size < kSectorSize || image_header[0] != 'S' ||
				image_header[1] != 'T' || image_header[2] != 'M' || image_header[3] != 0x32 ||
				image_header[0x49] != 0 || image_header[0x4A] != 2 ||
				image_header[0x6C] != 0x10) return KernelLoadResult::InvalidImage;

			const stduint image_size = ReadLe32(image_header + 0x4C);
			const uint32 entry_address = ReadLe32(image_header + 0x50);
			const stduint load_address = ReadLe32(image_header + 0x58);
			if (!image_size || image_size > file_size - kSectorSize ||
				load_address < kDdrLoadBegin || load_address >= kDdrLoadEnd ||
				image_size > kDdrLoadEnd - load_address ||
				(entry_address & ~stduint(1)) < load_address ||
				(entry_address & ~stduint(1)) - load_address >= image_size)
				return KernelLoadResult::InvalidImage;

			byte* image = reinterpret_cast<byte*>(load_address);
			const stduint loaded = filesystem.readfl(handle, Slice64{kSectorSize, image_size}, image);
			if (loaded != image_size) return KernelLoadResult::ImageRead;
			if (SumBytes(image, image_size) != ReadLe32(image_header + 0x44))
				return KernelLoadResult::Checksum;
			kernel_entry = entry_address;
			return KernelLoadResult::Success;
		}
		return found_fat ? KernelLoadResult::KernelNotFound : KernelLoadResult::NoFatPartition;
	}
}

// This one-shot loader uses a monotonic arena and hands the memory map to the kernel.
void* operator new(size_t size) { return LoaderAllocate(size); }
void* operator new[](size_t size) { return LoaderAllocate(size); }
void* operator new(size_t size, std::align_val_t alignment) {
	return LoaderAllocate(size, stduint(alignment));
}
void* operator new[](size_t size, std::align_val_t alignment) {
	return LoaderAllocate(size, stduint(alignment));
}
void operator delete(void*) noexcept {}
void operator delete[](void*) noexcept {}
void operator delete(void*, size_t) noexcept {}
void operator delete[](void*, size_t) noexcept {}
void operator delete(void*, std::align_val_t) noexcept {}
void operator delete[](void*, std::align_val_t) noexcept {}
void operator delete(void*, size_t, std::align_val_t) noexcept {}
void operator delete[](void*, size_t, std::align_val_t) noexcept {}

fn main() -> int {
	if (!init()) loop;
	GPIOA[3].enInterrupt();

	Circle circ(Point(200, 200), 200);
	Rectangle scrn_rect(Point(0, 0),
		Size2(BoardConfig::Ltdc::Panel::Width, BoardConfig::Ltdc::Panel::Height), Color::AliceBlue);

	LTDC[BoardConfig::Ltdc::Layer::Index].DrawRectangle(scrn_rect);

	uint32 kernel_entry = 0;
	const KernelLoadResult result = LoadKernelFromFat(kernel_entry);
	if (result != KernelLoadResult::Success) loop;
	Handler_t kernel = (Handler_t)kernel_entry;
	kernel();
	loop {
		LED.Toggle();
		SysDelay(2000);
	}
}

uni::OstreamTrait* con0_out;
static bool init() {
	if (!init_specific() || !init_clock()) return false;
	// LED
	LED.setMode(GPIOMode::OUT_PushPull);
	if (!XART4.canMode()) return false;
	if (!ConfigDeviceClock(uni::QrsDeviceList::XART4)) return false;
	if (!ConfigDeviceGPIN(uni::QrsDeviceList::XART4)) return false;
	XART4.setDataBits(BoardConfig::Xart4::DataBits)
		.setCheck(BoardConfig::Xart4::Check)
		.setStopBit(BoardConfig::Xart4::StopBit);
	if (!XART4.setMode(BoardConfig::Xart4::BaudRate)) return false;
	XART4.OutFormat("STM32MP13 loader\r\n");
	// DDR
	if (exist_ddr) {
		if (!init_ddr()) return false;
	}
	// LCD
	if (!ConfigDeviceGPIN(uni::QrsDeviceList::LTDC)) return false;
	// default polarity D'DP and LTDC_PCPOLARITY_IPC
	LTDC.HSPolarity = BoardConfig::Ltdc::Panel::HSPolarity;
	LTDC.VSPolarity = BoardConfig::Ltdc::Panel::VSPolarity;
	LTDC.DEPolarity = BoardConfig::Ltdc::Panel::DEPolarity;
	LTDC.PCPolarity = BoardConfig::Ltdc::Panel::PCPolarity;
	auto& hpara = LTDC.refHorizontal(); {
		hpara.active_len = BoardConfig::Ltdc::Panel::Width;
		hpara.back_porch = BoardConfig::Ltdc::Panel::HorizontalBackPorch;
		hpara.front_porch = BoardConfig::Ltdc::Panel::HorizontalFrontPorch;
		hpara.sync_len = BoardConfig::Ltdc::Panel::HorizontalSyncLength;
	}
	auto& vpara = LTDC.refVertical(); {
		vpara.active_len = BoardConfig::Ltdc::Panel::Height;
		vpara.back_porch = BoardConfig::Ltdc::Panel::VerticalBackPorch;
		vpara.front_porch = BoardConfig::Ltdc::Panel::VerticalFrontPorch;
		vpara.sync_len = BoardConfig::Ltdc::Panel::VerticalSyncLength;
	}
	if (LTDC.getFrequency() != BoardConfig::Ltdc::PixelClockHz) return false;
	if (!LTDC.setMode(Color(BoardConfig::Ltdc::Panel::BackgroundArgb))) return false;
	{
		LTDC_LAYER_t::LayerPara lpara{};
		lpara.roleaddr = reinterpret_cast<pureptr_t>(BoardConfig::Ltdc::Layer::FrameBufferBase);
		lpara.backcolor = Color(BoardConfig::Ltdc::Panel::BackgroundArgb);
		lpara.window = Rectangle(Point(0, 0),
			Size2(BoardConfig::Ltdc::Panel::Width, BoardConfig::Ltdc::Panel::Height));
		lpara.image_size = Size2(BoardConfig::Ltdc::Panel::Width, BoardConfig::Ltdc::Panel::Height);
		lpara.pixel_format = BoardConfig::Ltdc::Layer::Format;
		lpara.Alpha0 = BoardConfig::Ltdc::Layer::Alpha0;
		lpara.factor1_mode = BoardConfig::Ltdc::Layer::Factor1Mode;
		lpara.factor2_mode = BoardConfig::Ltdc::Layer::Factor2Mode;
		asrtret(LTDC[BoardConfig::Ltdc::Layer::Index].setMode(lpara));
	}
	con0_out = &VConsole;

	// EXTI
	GPIOA[3].setMode(GPIORupt::Anyedge);// USART2_RX
	GPIOG[10].setMode(GPIOMode::OUT_PushPull);// FDCAN1_TX
	GPIOA[3].setInterrupt(hand);
	GPIO[BoardConfig::Touch::InterruptPort][BoardConfig::Touch::InterruptPin].setMode(GPIOMode::INN);
	GPIO[BoardConfig::Touch::ResetPort][BoardConfig::Touch::ResetPin].setMode(GPIOMode::OUT) = 1;
	// SDCard
	asrtret(SDCard1.setMode());

	return true;
}

static bool init_ddr() {
	RCC.CSI.enAble(true);
	RCC.enSyscfg(true);
	MCE.enClock();
	TZC.enClock();
	TZC[TZCReg::GATE_KEEPER] = 0;
	TZC[TZCReg::REG_ID_ACCESSO] = 0xFFFFFFFF;// Allow DDR Region0 R/W  non secure for all IDs
	TZC[TZCReg::REG_ATTRIBUTESO] = 0xC0000001;
	TZC[TZCReg::GATE_KEEPER] |= 1;// Enable the access in secure Mode. filter 0 request close
	// Enable ETZPC & BACKUP SRAM for security
	ETZPC.enClock();
	BKPSRAM.enClock();
	BSEC[BSECReg::BSEC_DENABLE] = 0x47f;
	if (!DDR.setMode(DDRType::DDR3, BoardConfig::Ddr::Config)) return false;
	// Check DDR Write/Read
	{
		Letvar(tmpp, uint32*, BoardConfig::Ddr::Base);
		tmpp[0] = 0x55AAAA55;
		return *tmpp == 0x55AAAA55;
	}
}

bool init_clock() {
	using namespace RCCReg;
	RCC.Sysclock.getCoreFrequency();
	SysTick::enClock(1000);
	RCC.canMode();
	PWR.setDBP(true);
	// AKA __HAL_RCC_LSEDRIVE_CONFIG(RCC_LSEDRIVE_MEDIUMHIGH);
	RCC[BDCR].maset(_IMM(_BDCR::LSEDRV), 2, 0b10);
	// OSC PART:  Order: HSE HSI CSI LSI LSE PLL
	uni::RCC.HSE.setMode(false);// no-bypass
	uni::RCC.HSI.setMode(0, 0);// DIV1 and Cali(0x0)
	uni::RCC.CSI.setMode(0x10);
	uni::RCC.LSI.setMode();
	uni::RCC.LSE.setMode(false);// no-bypass

	if (!RCC.PLL1.setModePLL12(PLLMode::Fractional, PLL1Source::HSE,
		.m=3, .n=81, .p=1, .q=2, .r=2, .frac=0x800)) erro();

	if (!RCC.PLL2.setMode(BoardConfig::Ddr::ClockMode, BoardConfig::Ddr::ClockSource,
		//.m=3, .n=66, .p=2, .q=2, .r=1, .frac=0x1400)) erro();
		//.m=3, .n=50, .p=2, .q=2, .r=1, .frac=0)) erro();// for DDR 400M
		//.m=3, .n=62, .p=2, .q=2, .r=1, .frac=4096)) erro();// for DDR 500M
		BoardConfig::Ddr::ClockParameters)) erro();// for 533M

	bool if_range3 = true;
	if (!RCC.PLL3.setModePLL34(PLLMode::Fractional, PLL3Source::HSE, if_range3,
		.m=2, .n=34, .p=2, .q=17, .r=2, .frac=0x1a04)) erro();

	if (!ConfigDeviceClock(uni::QrsDeviceList::LTDC)) erro();

	bool state = true;

	// BUS PART:  Order: MPU ACLK HCLK PCLK4 PCLK5 PCLK1 PCLK2 PCLK3 PCLK6
	asserv(state) = RCC.Sysclock.setMode(SysclkSource::PLL1, 1);// PLL1 DIV2
	else erro();
	asserv(state) = RCC.AXIS.setMode(AxisSource::PLL2, 1);// PLL2 DIV1
	else erro();
	asserv(state) = RCC.MLAHB.setMode(MLAHBSource::PLL3, 0);// PLL3 DIV1
	else erro();
	// APBs
	RCC.APB4.setMode(1);// PCLK4 RCC_APB4_DIV2
	RCC.APB5.setMode(2);// PCLK5 RCC_APB5_DIV4
	RCC.APB1.setMode(1);// PCLK1 RCC_APB1_DIV2
	RCC.APB2.setMode(1);// PCLK2 RCC_APB2_DIV2
	RCC.APB3.setMode(1);// PCLK3 RCC_APB3_DIV2
	RCC.APB6.setMode(1);// PCLK6 RCC_APB6_DIV2
	// {unchk}
	bool compensate = false;
	// Note : The activation of the I/O Compensation Cell is recommended with communication  interfaces
	// (GPIO, SPI, FMC, XSPI ...)  when  operating at [HIGH frequencies] (refer to product datasheet)
	// The I/O Compensation Cell activation  procedure requires :
	// - The activation of the CSI clock
	// - The activation of the SYSCFG clock
	// - Enabling the I/O Compensation Cell : setting bit[0] of register SYSCFG_CCCSR
	// To do this please enable the block
	if (compensate) {
		RCC.CSI.enAble(true);
		RCC.enSyscfg(true);
		//{} HAL_EnableCompensationCell();
		Reference cmpcr(0x50020020);
		Reference cmpensetr(0x50020024);
		cmpensetr = 1;
		while (!cmpcr.bitof(8));
		cmpcr.rstof(1);
	}
	return true;
}

_ESYM_C void Error_Handler(void) { erro(); }
_ESYM_C void assert_failed(void) { erro(); }

// Global Data
VideoConsole VConsole(&LTDC[BoardConfig::Ltdc::Layer::Index], Rectangle(Point(0, 0),
	Size2(BoardConfig::Ltdc::Panel::Width, BoardConfig::Ltdc::Panel::Height)));

void LTDC_LAYER_t::DrawFont(const Point& disp, const DisplayFont& font, const String& str) const {}

void erro(const char*) {
	loop{
		LED.Toggle();
		SysDelay(2000);
	}
}

#if defined(_MPU_STM32MP13)// Thumb

_ESYM_C
void Default_Handler(void) {
	erro("");
}

// Internal References
_ESYM_C void Vectors(void) __attribute__((naked, section("RESET")));
_ESYM_C void Reset_Handler(void) __attribute__((naked, target("arm")));

// ExcRupt Handler
_ESYM_C void Undef_Handler(void) __attribute__((weak, alias("Default_Handler")));
_ESYM_C void SVC_Handler(void) __attribute__((weak, alias("Default_Handler")));
_ESYM_C void PAbt_Handler(void) __attribute__((weak, alias("Default_Handler")));
_ESYM_C void DAbt_Handler(void) __attribute__((weak, alias("Default_Handler")));
_ESYM_C void Rsvd_Handler(void) __attribute__((weak, alias("Default_Handler")));
_ESYM_C void IRQ_Handler(void) __attribute__((weak, alias("Default_Handler")));
_ESYM_C void FIQ_Handler(void) __attribute__((weak, alias("Default_Handler")));

_ESYM_C
void Vectors(void) {
	__asm__ volatile(
		".align 7                                         \n"
		"LDR    PC, =Reset_Handler                        \n"
		"LDR    PC, =Undef_Handler                        \n"
		"LDR    PC, =SVC_Handler                          \n"
		"LDR    PC, =PAbt_Handler                         \n"
		"LDR    PC, =DAbt_Handler                         \n"
		"LDR    PC, =Rsvd_Handler                         \n"
		"LDR    PC, =IRQ_Handler                          \n"
		"LDR    PC, =FIQ_Handler                          \n"
		);
}

#endif
