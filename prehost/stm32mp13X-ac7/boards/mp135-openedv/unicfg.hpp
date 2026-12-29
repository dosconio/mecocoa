// ATK-CLMP135B

#ifndef _MCCA_MP135_UNICFG_HPP_
#define _MCCA_MP135_UNICFG_HPP_

#include <cpp/MCU/ST/STM32MP13>
#include <cpp/Device/GPIO>
#include <cpp/MCU/_DEVLIST/DEVL-STM32.h>
#include <c/driver/UART.h>

namespace BoardConfig {
	namespace Gpio {
		struct StatusLed {
			enum : unsigned { Port = 'I', Pin = 3 };
			static constexpr uni::GPIOMode Mode = uni::GPIOMode::OUT;
			static constexpr bool ActiveHigh = true;
		};
		//    : ! The Pin also CONNECT the JTAG TCK. So using this is bad while debugging !
		struct Key {
			enum : unsigned { Port = 'F', Pin = 14 };
			static constexpr uni::GPIOMode Mode = uni::GPIOMode::IN_Pull;
			static constexpr bool ActiveHigh = false, PullUp = true;
			static constexpr uni::GPIORupt::RuptEdge Edge = uni::GPIORupt::Negedge;
		};
	}

	namespace Xart4 {
		// ATK-DLMP135 USB_TTL connects to UART4 through J7.
		enum : unsigned {
			TxPort = 'D', TxPin = 6, TxAlternateFunction = 8,
			RxPort = 'D', RxPin = 8, RxAlternateFunction = 8,
			BaudRate = 115200,
			DataBits = 8,
		};
		constexpr uni::UARTCheck Check = uni::UARTCheck::None;
		constexpr uni::UARTStopBit StopBit = uni::UARTStopBit::One;
		constexpr uni::ClockSource ClockSource = uni::ClockSource::HSI;
	}
	namespace Xart {
		inline uni::UART_t& Main = uni::XART4;

		struct Pins {
			unsigned TxPort, TxPin, RxPort, RxPin;
			unsigned TxAlternateFunction, RxAlternateFunction;
		};
		inline bool GetPins(unsigned id, Pins& pins) {
			switch (id) {
			case 4:
				pins = {
					Xart4::TxPort, Xart4::TxPin, Xart4::RxPort, Xart4::RxPin,
					Xart4::TxAlternateFunction, Xart4::RxAlternateFunction,
				};
				return true;
			default: return false;
			}
		}
	}
	namespace Ltdc {
		struct PinConfig {
			unsigned Port, Pin, AlternateFunction;
		};
		// LCD 888
		namespace Pins {
			constexpr PinConfig R0{ 'E', 11, 9 };
			constexpr PinConfig R1{ 'D', 4, 11 };
			constexpr PinConfig R2{ 'G', 7, 14 };
			constexpr PinConfig R3{ 'B', 12, 13 };
			constexpr PinConfig R4{ 'D', 14, 14 };
			constexpr PinConfig R5{ 'E', 7, 14 };
			constexpr PinConfig R6{ 'E', 13, 14 };
			constexpr PinConfig R7{ 'E', 9, 14 };
			constexpr PinConfig G0{ 'F', 5, 9 };
			constexpr PinConfig G1{ 'F', 1, 14 };
			constexpr PinConfig G2{ 'H', 13, 14 };
			constexpr PinConfig G3{ 'F', 3, 14 };
			constexpr PinConfig G4{ 'E', 12, 11 };
			constexpr PinConfig G5{ 'G', 0, 14 };
			constexpr PinConfig G6{ 'A', 12, 14 };
			constexpr PinConfig G7{ 'A', 15, 11 };
			constexpr PinConfig B0{ 'D', 5, 13 };
			constexpr PinConfig B1{ 'G', 8, 7 };
			constexpr PinConfig B2{ 'D', 10, 14 };
			constexpr PinConfig B3{ 'F', 2, 14 };
			constexpr PinConfig B4{ 'G', 15, 11 };
			constexpr PinConfig B5{ 'D', 15, 14 };
			constexpr PinConfig B6{ 'D', 1, 11 };
			constexpr PinConfig B7{ 'E', 15, 14 };
			constexpr PinConfig CLK{ 'D', 9, 13 };
			constexpr PinConfig HSYNC{ 'H', 10, 13 };
			constexpr PinConfig VSYNC{ 'G', 4, 11 };
			constexpr PinConfig DE{ 'H', 9, 11 };
			constexpr PinConfig All[] = {
				DE, CLK, HSYNC, VSYNC,
				R0, R1, R2, R3, R4, R5, R6, R7,
				G0, G1, G2, G3, G4, G5, G6, G7,
				B0, B1, B2, B3, B4, B5, B6, B7,
			};
		}
		namespace Backlight {
			enum : unsigned { Port = 'D', Pin = 13 };
			constexpr bool ActiveHigh = true;
		}
		namespace Panel {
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
			constexpr bool HSPolarity = false, VSPolarity = false;
			constexpr bool DEPolarity = false, PCPolarity = false;
		}
		namespace Layer {
			constexpr unsigned Index = 1;
			constexpr stduint FrameBufferBase = 0xC0000000u;
			constexpr uni::PixelFormat Format = uni::PixelFormat::RGB565;
			constexpr byte Alpha0 = 0;
			constexpr bool Factor1Mode = true, Factor2Mode = true;
		}
		constexpr uni::PLLPara_t PLL4Parameters = { 2, 38, 12, 14, 6, 4096 };
		//.m=2, .n=35, .p=12, .q=14, .r=6, .frac=0)) erro();   // 30M for LTDC
		constexpr uni::PLLMode PLL4Mode = uni::PLLMode::Fractional;
		constexpr uni::PLL4Source::PLL3SourceType PLL4ClockSource = uni::PLL4Source::HSE;
		constexpr bool PLL4InputRange = true;
		constexpr unsigned PixelClockHz = 33000000;// PLL4.Q
	}
	namespace Touch {
		constexpr bool Enabled = true;
		enum : unsigned {
			SclPort = 'H', SclPin = 3,
			SdaPort = 'D', SdaPin = 7,
			ResetPort = 'I', ResetPin = 2,
			InterruptPort = 'I', InterruptPin = 0,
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
	namespace Ddr {
		constexpr stduint Base = 0xC0000000u;
		constexpr stduint Size = 512u * 1024u * 1024u;
		constexpr uni::PLLMode ClockMode = uni::PLLMode::Fractional;
		constexpr uni::PLL1Source::PLL1SourceType ClockSource = uni::PLL1Source::HSE;
		constexpr uni::PLLPara_t ClockParameters = { 3, 66, 2, 2, 1, 5120 };
		constexpr uni::DDRConfig Config = {
			.info = {
				.name = "MP135-OPENEDV-DDR3-512MiB",
				.speed = 533000,
				.size = Size,
			},
			.c_reg = {
				.MSTR = 0x00040401U,
				.MRCTRL0 = 0x00000010U,
				.MRCTRL1 = 0x00000000U,
				.DERATEEN = 0x00000000U,
				.DERATEINT = 0x00800000U,
				.PWRCTL = 0x00000000U,
				.PWRTMG = 0x00400010U,
				.HWLPCTL = 0x00000000U,
				.RFSHCTL0 = 0x00210000U,
				.RFSHCTL3 = 0x00000000U,
				.CRCPARCTL0 = 0x00000000U,
				.ZQCTL0 = 0xC2000040U,
				.DFITMG0 = 0x02050105U,
				.DFITMG1 = 0x00000202U,
				.DFILPCFG0 = 0x07000000U,
				.DFIUPD0 = 0xC0400003U,
				.DFIUPD1 = 0x00000000U,
				.DFIUPD2 = 0x00000000U,
				.DFIPHYMSTR = 0x00000000U,
				.ODTMAP = 0x00000001U,
				.DBG0 = 0x00000000U,
				.DBG1 = 0x00000000U,
				.DBGCMD = 0x00000000U,
				.POISONCFG = 0x00000000U,
				.PCCFG = 0x00000010U,
			},
			.c_timing = {
				.RFSHTMG = 0x0081008BU,
				.DRAMTMG0 = 0x121B2414U,
				.DRAMTMG1 = 0x000A041BU,
				.DRAMTMG2 = 0x0607080FU,
				.DRAMTMG3 = 0x0050400CU,
				.DRAMTMG4 = 0x07040607U,
				.DRAMTMG5 = 0x06060403U,
				.DRAMTMG6 = 0x02020002U,
				.DRAMTMG7 = 0x00000202U,
				.DRAMTMG8 = 0x00001005U,
				.DRAMTMG14 = 0x000000A0U,
				.ODTCFG = 0x06000600U,
			},
			.c_map = {
				0x00000000U, 0x00080808U, 0x00000000U, 0x00000000U,
				0x00001F1FU, 0x07070707U, 0x0F070707U, 0x00000000U,
				0x00000000U, 0x00000000U, 0x00000000U, 0x00000000U,
			},
			.c_perf = {
				.SCHED = 0x00000F01U,
				.SCHED1 = 0x00000000U,
				.PERFHPR1 = 0x00000001U,
				.PERFLPR1 = 0x04000200U,
				.PERFWR1 = 0x08000400U,
				.PCFGR_0 = 0x00000000U,
				.PCFGW_0 = 0x00000000U,
				.PCFGQOS0_0 = 0x00100009U,
				.PCFGQOS1_0 = 0x00000020U,
				.PCFGWQOS0_0 = 0x01100B03U,
				.PCFGWQOS1_0 = 0x01000200U,
				.PCFGR_1 = 0x00000000U,
				.PCFGW_1 = 0x00000000U,
				.PCFGQOS0_1 = 0x00000000U,
				.PCFGQOS1_1 = 0x00000000U,
				.PCFGWQOS0_1 = 0x00000000U,
				.PCFGWQOS1_1 = 0x00000000U,
			},
			.p_reg = {
				.PGCR = 0x01442E02U,
				.ACIOCR = 0x10400812U,
				.DXCCR = 0x00000C40U,
				.DSGCR = 0xF200011FU,
				.DCR = 0x0000000BU,
				.ODTCR = 0x00010000U,
				.ZQ0CR1 = 0x00000038U,
				.DX0GCR = 0x0000CE81U,
				.DX1GCR = 0x0000CE81U,
				.DX2GCR = 0x00000000U,
				.DX3GCR = 0x00000000U,
			},
			.p_timing = {
				.PTR0 = 0x0022AA5BU,
				.PTR1 = 0x04841104U,
				.PTR2 = 0x042DA068U,
				.DTPR0 = 0x36D477D0U,
				.DTPR1 = 0x098B00D8U,
				.DTPR2 = 0x10023600U,
				.MR0 = 0x00000830U,
				.MR1 = 0x00000000U,
				.MR2 = 0x00000208U,
				.MR3 = 0x00000000U,
			},
		};
	}
}

inline static bool ConfigDeviceGPIN(uni::QrsDeviceList device) {
	switch (device) {
	case uni::QrsDeviceList::XART4: {
		BoardConfig::Xart::Pins pins{};
		if (!BoardConfig::Xart::GetPins(4, pins)) return false;
		const auto& tx = uni::GPIO[pins.TxPort][pins.TxPin];
		tx.setMode(uni::GPIOMode::OUT_AF_PushPull, uni::GPIOSpeed::Veryhigh);
		tx.setPull(true);
		if (!tx._set_alternate((byte)pins.TxAlternateFunction)) return false;
		const auto& rx = uni::GPIO[pins.RxPort][pins.RxPin];
		rx.setMode(uni::GPIOMode::OUT_AF_PushPull, uni::GPIOSpeed::Veryhigh);
		rx.setPull(true);
		return rx._set_alternate((byte)pins.RxAlternateFunction);
	}
	case uni::QrsDeviceList::LTDC: {
		const auto& backlight = uni::GPIO[BoardConfig::Ltdc::Backlight::Port]
			[BoardConfig::Ltdc::Backlight::Pin];
		backlight.setMode(uni::GPIOMode::OUT_PushPull, uni::GPIOSpeed::Veryhigh);
		backlight.setPull(true);
		backlight = !BoardConfig::Ltdc::Backlight::ActiveHigh;
		for (const auto& pin : BoardConfig::Ltdc::Pins::All) {
			const auto& gpio = uni::GPIO[pin.Port][pin.Pin];
			gpio.setMode(uni::GPIOMode::OUT_AF_PushPull, uni::GPIOSpeed::Veryhigh);
			if (!gpio._set_alternate((byte)pin.AlternateFunction)) return false;
		}
		return true;
	}
	default: return false;
	}
}

inline static bool ConfigDeviceClock(uni::QrsDeviceList device) {
	switch (device) {
	case uni::QrsDeviceList::XART4:
		return uni::RCC.setPeriphClock(uni::PeriphClock::UART4,
			BoardConfig::Xart4::ClockSource);
	case uni::QrsDeviceList::LTDC:
		return uni::RCC.PLL4.setMode(BoardConfig::Ltdc::PLL4Mode,
			BoardConfig::Ltdc::PLL4ClockSource, BoardConfig::Ltdc::PLL4InputRange,
			BoardConfig::Ltdc::PLL4Parameters);
	default: return false;
	}
}

#endif
