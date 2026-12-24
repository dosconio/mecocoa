// If you use this file, add current directory to include path.

#ifndef _MCCA_H7_UNICFG_HPP_
#define _MCCA_H7_UNICFG_HPP_

#include "../../../../include/mecocoa.hpp"
#include <cpp/Device/GPIO>
#include <cpp/Device/UART>
#include <cpp/Device/RCC/RCC>
#include <cpp/Device/SAI>
#include <cpp/Device/FMC>
#include <cpp/Device/SD.hpp>
#include <c/driver/RealtimeClock.h>
#include <cpp/MCU/_DEVLIST/DEVL-STM32.h>
#include "../../../../devdriv/audio/aucoder.hpp"
#include "../../../../devdriv/net/netphy.hpp"

#define BOARD_CONFIG_GPIO_DEVICES 1

// An example of STM32H743 openedv board configuration.
// - 由于 DCmI 与SD/JTAG冲突，所以本配置不考虑 DCMI
// - H4 H5 IIC-Bus同时驱动：24C02(EEPROM)、PCF8574、MPU9250、AP3216C、WM8978(音频)
#if 1
namespace BoardConfig {
	namespace Dma {
		constexpr bool Dma1Enabled = true;
		constexpr bool Dma2Enabled = false;
	}
	struct Ethernet {
		static constexpr bool Enabled = true;
		struct PinConfig {
			unsigned Port, Pin, AlternateFunction;
		};
		inline static constexpr PinConfig Pins[] = {
			{ 'A', 1, 11 }, { 'A', 2, 11 }, { 'A', 7, 11 }, { 'B', 11, 11 },
			{ 'C', 1, 11 }, { 'C', 4, 11 }, { 'C', 5, 11 }, { 'G', 13, 11 }, { 'G', 14, 11 },
		};
		static constexpr stduint DescriptorCount = 4;
		static constexpr stduint DescriptorBase = 0x30040000;
		static constexpr stduint ReceiveBufferBase = 0x30040200;
		static constexpr stduint ReceiveBufferSize = 1536;
		static constexpr stduint DmaMemorySize = 8192;
		inline static constexpr byte MacAddress[6] = { 0x02, 0x00, 0x00, 0x00, 0x00, 0x96 };
	};
	struct EthernetPhy {
		inline static constexpr const EthernetPhyDriver* Driver = &EthernetPhyYT8512;
		static constexpr unsigned Address = 0;
		static constexpr unsigned ResetPort = 'H', ResetSdaPin = 5, ResetSclPin = 4;
		static constexpr unsigned ResetExpanderAddress = 0x20, ResetExpanderBit = 7;
		static constexpr bool ResetAssertHigh = false;
		static constexpr unsigned ResetDelayMs = 100, ResetIicDelayLoops = 500;
	};
	namespace AudioCodec {
		constexpr AudioCodecControlMode Mode = AudioCodecControlMode::I2CProbe;
		constexpr const char* ControlBus = "i2c-soft@PH4-PH5";
		constexpr unsigned InitialVolumePercent = 40;
		inline constexpr AudioI2cCodecCandidate Candidates[] = {
			{ &AudioCodecES8388, 0x10 },
			{ &AudioCodecWM8978, 0x1A },
		};
		constexpr stduint CandidateCount = numsof(Candidates);
	}
	namespace Sai {
		constexpr uni::SAIProtocol_E Protocol = uni::SAIProtocol_E::I2S;
		constexpr bool SAI1Enabled = true;
		constexpr bool SAI2Enabled = false;
		constexpr unsigned SAI1TxDmaController = 1;
		constexpr unsigned SAI1TxDmaStream = 5;
		constexpr unsigned SAI1RxDmaController = 0;
		constexpr unsigned SAI1RxDmaStream = 0;
		constexpr unsigned SAI2TxDmaController = 0;
		constexpr unsigned SAI2TxDmaStream = 0;
		constexpr unsigned SAI2RxDmaController = 0;
		constexpr unsigned SAI2RxDmaStream = 0;
		struct PinConfig {
			const char* Name;
			unsigned Port, Pin, AlternateFunction;
		};
		struct PinSet {
			const PinConfig* Pins;
			stduint Count;
		};
		constexpr PinConfig SAI1PinMap[] = {
			{ "MCLK", 'E', 2, 6 }, { "FS", 'E', 4, 6 },
			{ "SCK", 'E', 5, 6 }, { "SD", 'E', 6, 6 },
		};
		constexpr PinSet SAI1Pins = { SAI1PinMap, numsof(SAI1PinMap) };
		constexpr PinSet SAI2Pins = { nullptr, 0 };
		constexpr uni::ClockSource SAI1ClockSource = uni::ClockSource::PLL2;
		constexpr uni::ClockSource SAI2ClockSource = uni::ClockSource::PLL2;
		constexpr unsigned OutputSampleRate = 44100;
		constexpr unsigned OutputMckDivider = 12;
		constexpr byte OutputInstance = 1;
		constexpr byte OutputBlock = 1;
		constexpr stduint DmaBufferBase = 0x30000000;
		constexpr stduint DmaBufferBytes = 8192;
		constexpr unsigned DmaBufferCount = 2;
		constexpr stduint DmaReservedBytes = DmaBufferBytes * DmaBufferCount;
		constexpr uni::PLLPara_t SAI1PLL2 = { 25, 271, 2, 2, 2, 0 };
		constexpr uni::PLLSource::PLLSource SAI1PLL2Source = uni::PLLSource::HSE;
		constexpr unsigned SAI1PLL2InputRange = 0;
		constexpr unsigned SAI1PLL2VcoSelect = 0;
	}

	namespace Gpio {
		struct LedConfig {
			const char* Identifier;
			uni::Color Color;
			unsigned Port, Pin;
			bool ActiveHigh;
		};
		struct KeyConfig {
			const char* Identifier;
			unsigned Port, Pin;
			bool ActiveHigh, PullUp;
		};

		struct LedBlue {
			enum : unsigned { Port = 'B', Pin = 0 };
			static constexpr uni::GPIOMode Mode = uni::GPIOMode::OUT;
			static constexpr bool ActiveHigh = false;
		};
		struct LedRed {
			enum : unsigned { Port = 'B', Pin = 1 };
			static constexpr uni::GPIOMode Mode = uni::GPIOMode::OUT;
			static constexpr bool ActiveHigh = false;
		};
		using StatusLed = LedBlue;
		using ErrorLed = LedRed;
		struct KeyUp {
			enum : unsigned { Port = 'A', Pin = 0 };
			static constexpr uni::GPIOMode Mode = uni::GPIOMode::IN_Pull;
			static constexpr bool ActiveHigh = true, PullUp = false;
			static constexpr uni::GPIORupt::RuptEdge Edge = uni::GPIORupt::Posedge;
		};
		struct KeyLeft {
			enum : unsigned { Port = 'C', Pin = 13 };
			static constexpr uni::GPIOMode Mode = uni::GPIOMode::IN_Pull;
			static constexpr bool ActiveHigh = false, PullUp = true;
			static constexpr uni::GPIORupt::RuptEdge Edge = uni::GPIORupt::Negedge;
		};
		struct KeyDown {
			enum : unsigned { Port = 'H', Pin = 2 };
			static constexpr uni::GPIOMode Mode = uni::GPIOMode::IN_Pull;
			static constexpr bool ActiveHigh = false, PullUp = true;
			static constexpr uni::GPIORupt::RuptEdge Edge = uni::GPIORupt::Negedge;
		};
		struct KeyRight {
			enum : unsigned { Port = 'H', Pin = 3 };
			static constexpr uni::GPIOMode Mode = uni::GPIOMode::IN_Pull;
			static constexpr bool ActiveHigh = false, PullUp = true;
			static constexpr uni::GPIORupt::RuptEdge Edge = uni::GPIORupt::Negedge;
		};

		inline const LedConfig Leds[] = {
			{ "blue", uni::Color::Blue, LedBlue::Port, LedBlue::Pin, LedBlue::ActiveHigh },
			{ "red", uni::Color::Red, LedRed::Port, LedRed::Pin, LedRed::ActiveHigh },
		};
		constexpr stduint LedCount = numsof(Leds);
		constexpr KeyConfig Keys[] = {
			{ "up", KeyUp::Port, KeyUp::Pin, KeyUp::ActiveHigh, KeyUp::PullUp },
			{ "left", KeyLeft::Port, KeyLeft::Pin, KeyLeft::ActiveHigh, KeyLeft::PullUp },
			{ "down", KeyDown::Port, KeyDown::Pin, KeyDown::ActiveHigh, KeyDown::PullUp },
			{ "right", KeyRight::Port, KeyRight::Pin, KeyRight::ActiveHigh, KeyRight::PullUp },
		};
		constexpr stduint KeyCount = numsof(Keys);
	}
	namespace Xart1 {
		enum : unsigned {
			TxPort = 'A', TxPin = 9,
			RxPort = 'A', RxPin = 10,
		};
	}
	namespace Xart {
		inline uni::UART_t& Main = uni::XART1;

		struct Pins {
			unsigned TxPort, TxPin, RxPort, RxPin;
		};
		inline bool GetPins(unsigned id, Pins& pins) {
			switch (id) {
			case 1:
				pins = { Xart1::TxPort, Xart1::TxPin, Xart1::RxPort, Xart1::RxPin };
				return true;
			default: return false;
			}
		}
	}
	namespace Ltdc {
		struct PinConfig {
			unsigned Port, Pin, AlternateFunction;
		};
		namespace Pins {
			constexpr PinConfig R0{};
			constexpr PinConfig R1{};
			constexpr PinConfig R2{};
			constexpr PinConfig R3{ 'H', 9, 14 };
			constexpr PinConfig R4{ 'H', 10, 14 };
			constexpr PinConfig R5{ 'H', 11, 14 };
			constexpr PinConfig R6{ 'H', 12, 14 };
			constexpr PinConfig R7{ 'G', 6, 14 };
			constexpr PinConfig G0{};
			constexpr PinConfig G1{};
			constexpr PinConfig G2{ 'H', 13, 14 };
			constexpr PinConfig G3{ 'H', 14, 14 };
			constexpr PinConfig G4{ 'H', 15, 14 };
			constexpr PinConfig G5{ 'I', 0, 14 };
			constexpr PinConfig G6{ 'I', 1, 14 };
			constexpr PinConfig G7{ 'I', 2, 14 };
			constexpr PinConfig B0{};
			constexpr PinConfig B1{};
			constexpr PinConfig B2{};
			constexpr PinConfig B3{ 'G', 11, 14 };
			constexpr PinConfig B4{ 'I', 4, 14 };
			constexpr PinConfig B5{ 'I', 5, 14 };
			constexpr PinConfig B6{ 'I', 6, 14 };
			constexpr PinConfig B7{ 'I', 7, 14 };
			constexpr PinConfig CLK{ 'G', 7, 14 };
			constexpr PinConfig HSYNC{ 'I', 10, 14 };
			constexpr PinConfig VSYNC{ 'I', 9, 14 };
			constexpr PinConfig DE{ 'F', 10, 14 };
			constexpr PinConfig All[] = {
				R3, R4, R5, R6, R7,
				G2, G3, G4, G5, G6, G7,
				B3, B4, B5, B6, B7,
				CLK, HSYNC, VSYNC, DE,
			};
		}
		namespace Backlight {
			enum : unsigned { Port = 'B', Pin = 5 };
			constexpr bool ActiveHigh = true;
		}
		namespace Panel {
			// Shared by both LTDC hardware layers.
			// Values only: no global objects or initialization order dependencies.
			enum : unsigned {
				HorizontalSyncLength = 48,
				HorizontalBackPorch = 88,
				Width = 800,
				HorizontalFrontPorch = 40,
				VerticalSyncLength = 3,
				VerticalBackPorch = 32,
				Height = 480,
				VerticalFrontPorch = 13,
				BackgroundArgb = 0xFF000000u,
			};
		}
	}
	namespace Usb {
		namespace Otg2 {
			constexpr UsbRole DefaultRole = UsbRole::Host;
			enum : unsigned {
				DmPort = 'A', DmPin = 11,
				DpPort = 'A', DpPin = 12,
				AlternateFunction = 10,
				SdaPort = 'H', SdaPin = 5,
				SclPort = 'H', SclPin = 4,
				PowerAddress7 = 0x20, PowerBit = 3,
				PowerActiveHigh = 1,
				IicDelayLoops = 500,
				PowerStableMs = 500,
				DisconnectMs = 100,
				ClockTimeoutMs = 100,
				VbusSensing = 0,
				HostChannels = 8,
				MscWriteEnabled = 0,
				HostDebounceMs = 100,
				HostResetHoldMs = 100,
				HostEnableTimeoutMs = 100,
				HostRecoveryMs = 20,
				HostEnumerationTimeoutMs = 3000,
				HostRetryDelayMs = 100,
				HostRetryLimit = 2,
				// Prototype identity inherited from the board's USB examples.
				DeviceVendorId = 0x0483,
				DeviceProductId = 0x5740,
			};
		}
	}
	namespace Touch {
		// GT9xx on the RGB panel; GPIO port names are ASCII letters.
		constexpr bool Enabled = true;
		enum : unsigned {
			SclPort = 'H', SclPin = 6,
			SdaPort = 'I', SdaPin = 3,
			ResetPort = 'I', ResetPin = 8,
			InterruptPort = 'H', InterruptPin = 7,
			Address7 = 0x14,
			MaxContacts = 5,
			SwapXY = 0, MirrorX = 0, MirrorY = 0,
			IicDelayLoops = 500,
			ReadyRetryTicks = 1,
			ReadyTimeoutMs = 30,
			IoRetryLimit = 3,
			IoRetryDelayMs = 20,
			MoveLogPeriodMs = 100,
		};
	}

	namespace Sdmmc1 {
		constexpr uni::SDMMC1_CLKSRC ClockSource = uni::SDMMC1_CLKSRC::PLL1Q;
		constexpr bool ClockOnRisingEdge = false;
		struct PinConfig {
			const char* Signal;
			unsigned Port, Pin, AlternateFunction;
		};
		constexpr PinConfig Pins[] = {
			{ "D0", 'C', 8, 12 },
			{ "D1", 'C', 9, 12 },
			{ "D2", 'C', 10, 12 },
			{ "D3", 'C', 11, 12 },
			{ "CLK", 'C', 12, 12 },
			{ "CMD", 'D', 2, 12 },
		};
	}

	namespace Sdram {
		constexpr stduint Base = FMC_SDRAM_BANK1_BASE;
		constexpr stduint Size = 32u * 1024u * 1024u;
		// Keep the first MiB outside the allocator for the framebuffer and low-address tests.
		constexpr stduint ReservedSize = 1u * 1024u * 1024u;
		struct PinConfig {
			unsigned Port, Pin, AlternateFunction;
		};
		constexpr unsigned AlternateFunction = 12;

		constexpr PinConfig D0{ 'D', 14, AlternateFunction };
		constexpr PinConfig D1{ 'D', 15, AlternateFunction };
		constexpr PinConfig D2{ 'D', 0, AlternateFunction };
		constexpr PinConfig D3{ 'D', 1, AlternateFunction };
		constexpr PinConfig D4{ 'E', 7, AlternateFunction };
		constexpr PinConfig D5{ 'E', 8, AlternateFunction };
		constexpr PinConfig D6{ 'E', 9, AlternateFunction };
		constexpr PinConfig D7{ 'E', 10, AlternateFunction };
		constexpr PinConfig D8{ 'E', 11, AlternateFunction };
		constexpr PinConfig D9{ 'E', 12, AlternateFunction };
		constexpr PinConfig D10{ 'E', 13, AlternateFunction };
		constexpr PinConfig D11{ 'E', 14, AlternateFunction };
		constexpr PinConfig D12{ 'E', 15, AlternateFunction };
		constexpr PinConfig D13{ 'D', 8, AlternateFunction };
		constexpr PinConfig D14{ 'D', 9, AlternateFunction };
		constexpr PinConfig D15{ 'D', 10, AlternateFunction };

		constexpr PinConfig A0{ 'F', 0, AlternateFunction };
		constexpr PinConfig A1{ 'F', 1, AlternateFunction };
		constexpr PinConfig A2{ 'F', 2, AlternateFunction };
		constexpr PinConfig A3{ 'F', 3, AlternateFunction };
		constexpr PinConfig A4{ 'F', 4, AlternateFunction };
		constexpr PinConfig A5{ 'F', 5, AlternateFunction };
		constexpr PinConfig A6{ 'F', 12, AlternateFunction };
		constexpr PinConfig A7{ 'F', 13, AlternateFunction };
		constexpr PinConfig A8{ 'F', 14, AlternateFunction };
		constexpr PinConfig A9{ 'F', 15, AlternateFunction };
		constexpr PinConfig A10{ 'G', 0, AlternateFunction };
		constexpr PinConfig A11{ 'G', 1, AlternateFunction };
		constexpr PinConfig A12{ 'G', 2, AlternateFunction };

		constexpr PinConfig BankAddress0{ 'G', 4, AlternateFunction };
		constexpr PinConfig BankAddress1{ 'G', 5, AlternateFunction };
		constexpr PinConfig ByteLane0{ 'E', 0, AlternateFunction };
		constexpr PinConfig ByteLane1{ 'E', 1, AlternateFunction };
		constexpr PinConfig Clock{ 'G', 8, AlternateFunction };
		constexpr PinConfig ClockEnable{ 'C', 3, AlternateFunction };
		constexpr PinConfig ChipEnable{ 'C', 2, AlternateFunction };
		constexpr PinConfig RowAddressStrobe{ 'F', 11, AlternateFunction };
		constexpr PinConfig ColumnAddressStrobe{ 'G', 15, AlternateFunction };
		constexpr PinConfig WriteEnable{ 'C', 0, AlternateFunction };

		constexpr PinConfig All[] = {
			D0, D1, D2, D3, D4, D5, D6, D7,
			D8, D9, D10, D11, D12, D13, D14, D15,
			A0, A1, A2, A3, A4, A5, A6,
			A7, A8, A9, A10, A11, A12,
			BankAddress0, BankAddress1, ByteLane0, ByteLane1,
			Clock, ClockEnable, ChipEnable,
			RowAddressStrobe, ColumnAddressStrobe, WriteEnable,
		};

		constexpr uni::SDRAMInit ControllerConfig = {
			.bank = uni::SDRAMBank::Bank1,
			.column = uni::SDRAMColumn::C9,
			.row = uni::SDRAMRow::R13,
			.dataWidth = uni::SDRAMDataWidth::W16,
			.bankNum = uni::SDRAMBankNum::Four,
			.cas = uni::SDRAMCas::CL2,
			.writeProtection = false,
			.clockPeriod = uni::SDRAMClock::C2,
			.readBurst = true,
			.readPipe = uni::SDRAMReadPipe::NoDelay,
		};
		constexpr uni::SDRAMTiming Timing = {
			.loadToActive = 2,
			.exitSelfRefresh = 8,
			.selfRefreshTime = 6,
			.rowCycle = 7,// TRC 6→7：60ns→70ns ≥ W9825G6KH tRC min 65ns
			.writeRecovery = 2,
			.rpDelay = 2,
			.rcdDelay = 2,
		};
		constexpr uni::SDRAMTarget CommandTarget = uni::SDRAMTarget::Bank1;
		enum : unsigned {
			PowerUpDelayUs = 500,// 时钟配置使能后至少延时 200us
			AutoRefreshCount = 8,// 自动刷新 8 次
			ModeRegister = 0x0220,// 突发长度 1、顺序突发、CAS 2、标准模式、单次写突发
			RefreshRate = 761,// COUNT = 64*1000*100/8192 - 20 = 761
		};
	}
	namespace Clock {
		constexpr unsigned HSEHz = 25000000;
		constexpr bool HSEBypass = false;
		constexpr unsigned LSEHz = 32768;
		constexpr bool LSEBypass = false;

		constexpr uni::SysclkSource::RCCSysclockSource PLL1InputSource = uni::SysclkSource::HSE;
		constexpr uni::RCCClockConfig_t SystemConfig = {
			.UsePLL1 = true,
			.HSEHz = HSEHz,
			.HSEBypass = HSEBypass,
			.Supply = uni::PWRSupply::LDO,
			.VoltageScale = uni::PWRVoltageScale::SCALE1,
			.FlashLatency = 2,
			.AHBPrescaler = 1,
			.APB3Prescaler = 1,
			.APB1Prescaler = 1,
			.APB2Prescaler = 1,
			.APB4Prescaler = 2,
			.PLL1InputRange = 2,
			.PLL1VcoSelect = 0,
			.PLL1Parameters = { 5, 160, 2, 4, 4, 0 },
			.SysTickFrequency = 1000,
		};

		// ---- LTDC 像素时钟：PLL3.R = 33MHz ----
		// HSE=25MHz：VCO = 25/5*160 = 800MHz，R = 800/24 ≈ 33.3MHz
		constexpr uni::PLLPara_t LTDC_PLL3 = { 5, 160, 2, 2, 24, 0 };
		constexpr uni::PLLSource::PLLSource LTDC_PLL3Source = uni::PLLSource::HSE;
		constexpr unsigned LTDC_PLL3InputRange = 2;
		constexpr unsigned LTDC_PLL3VcoSelect = 0;
	}
	namespace Rtc {
		constexpr bool Enabled = true;
		constexpr uni::RTCClockSource ClockSource = uni::RTCClockSource::LSE;
		constexpr uni::RTCHourFormat HourFormat = uni::RTCHourFormat::Hour24;
		constexpr stduint AsynchPrediv = 127;
		constexpr stduint SynchPrediv = 255;
	}
}



inline static bool ConfigSaiPins(const BoardConfig::Sai::PinSet& pin_set) {
	if (!pin_set.Pins || !pin_set.Count) return false;
	for (stduint i = 0; i < pin_set.Count; ++i) {
		const auto& pin = pin_set.Pins[i];
		uni::GPIO[pin.Port].enClock(true);
		const auto& gpio = uni::GPIO[pin.Port][pin.Pin];
		gpio.setMode(uni::GPIOMode::OUT_AF_PushPull, uni::GPIOSpeed::Veryhigh);
		gpio.setPull(true);
		if (!gpio._set_alternate((byte)pin.AlternateFunction)) return false;
	}
	return true;
}

inline static bool ConfigDeviceGPIN(uni::QrsDeviceList dev) {
	using namespace uni;
	switch (dev) {
	case QrsDeviceList::LTDC:
		for (unsigned i = 0; i < sizeof(BoardConfig::Ltdc::Pins::All) / sizeof(BoardConfig::Ltdc::Pins::All[0]); ++i) {
			const auto& pin = BoardConfig::Ltdc::Pins::All[i];
			const auto& gpio = uni::GPIO[pin.Port][pin.Pin];
			gpio.setMode(uni::GPIOMode::OUT_AF_PushPull, uni::GPIOSpeed::Veryhigh);
			if (!gpio._set_alternate((byte)pin.AlternateFunction)) return false;
		}
		{
			const auto& backlight = uni::GPIO[BoardConfig::Ltdc::Backlight::Port][BoardConfig::Ltdc::Backlight::Pin];
			backlight.setMode(uni::GPIOMode::OUT_PushPull, uni::GPIOSpeed::Veryhigh);
			backlight.setPull(true);
			backlight = BoardConfig::Ltdc::Backlight::ActiveHigh;
		}
		return true;
	case QrsDeviceList::SAI1:
		return ConfigSaiPins(BoardConfig::Sai::SAI1Pins);
	case QrsDeviceList::SAI2:
		return ConfigSaiPins(BoardConfig::Sai::SAI2Pins);
	case QrsDeviceList::Sdmmc1:
		for (const auto& pin : BoardConfig::Sdmmc1::Pins) {
			const auto& gpio = uni::GPIO[pin.Port][pin.Pin];
			gpio.setMode(uni::GPIOMode::OUT_AF_PushPull, uni::GPIOSpeed::High);
			if (!gpio._set_alternate((byte)pin.AlternateFunction)) return false;
		}
		return true;
	case QrsDeviceList::FmcSDRAM:
		for (unsigned i = 0; i < sizeof(BoardConfig::Sdram::All) / sizeof(BoardConfig::Sdram::All[0]); ++i) {
			const auto& pin = BoardConfig::Sdram::All[i];
			const auto& gpio = uni::GPIO[pin.Port][pin.Pin];
			gpio.setMode(uni::GPIOMode::OUT_AF_PushPull, uni::GPIOSpeed::Veryhigh);
			gpio.setPull(true);
			if (!gpio._set_alternate((byte)pin.AlternateFunction)) return false;
		}
		return true;
	default:
		return false;
	}
}
inline static bool ConfigDeviceClock(uni::QrsDeviceList dev) {
	using namespace uni;
	switch (dev) {
	case QrsDeviceList::LTDC:
		if (!uni::RCC.PLL3.setMode(
			BoardConfig::Clock::LTDC_PLL3Source,
			BoardConfig::Clock::LTDC_PLL3InputRange,
			BoardConfig::Clock::LTDC_PLL3VcoSelect,
			BoardConfig::Clock::LTDC_PLL3))
			return false;
		break;
	case QrsDeviceList::SAI1:
		if (!RCC.PLL2.setMode(
			BoardConfig::Sai::SAI1PLL2Source,
			BoardConfig::Sai::SAI1PLL2InputRange,
			BoardConfig::Sai::SAI1PLL2VcoSelect,
			BoardConfig::Sai::SAI1PLL2))
			return false;
		return RCC.setPeriphClock(PeriphClock::SAI1,
			BoardConfig::Sai::SAI1ClockSource);
	case QrsDeviceList::SAI2:
		return RCC.setPeriphClock(PeriphClock::SAI23,
			BoardConfig::Sai::SAI2ClockSource);
	case QrsDeviceList::RTC:
		if (BoardConfig::Rtc::ClockSource != RTCClockSource::LSE) return true;
		LSE_VALUE = BoardConfig::Clock::LSEHz;
		return RCC.LSE.setMode(true, BoardConfig::Clock::LSEBypass);
	default:
		return false;
	}
	return true;
}

#endif
#endif
