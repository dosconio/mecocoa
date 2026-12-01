// ASCII CPP-ISO11 TAB4 LF
// ModuTitle: Ethernet platform device
// Copyright: Dosconio Mecocoa, BSD 3-Clause License

#include "../../include/mecocoa.hpp"

#if defined(_MCU_STM32H7x)
#include <cpp/Device/Network/ETH.hpp>
#include <cpp/Device/IIC>
#include <cpp/Device/SysTick>
#include <c/prochip/CortexM7.h>
#include "netphy.hpp"
#include "unicfg.hpp"

_ESYM_C void R_ETH_INIT();

__attribute__((section(".init.rmod")))
extern const RMOD_LIST RMOD_LIST_ETH{
	R_ETH_INIT,
	"ETH",
	{}
};

namespace {
	using namespace uni;
	DeviceNode* ethernet_node = nullptr;
	DeviceNode* phy_node = nullptr;

	static bool RegisterPhyNode(const EthernetPhyDriver* driver, byte address) {
		if (!driver || !driver->NodeName || !driver->DriverName || !driver->GetDevice || !ethernet_node)
			return false;
		if (!phy_node) {
			phy_node = Devsman::RegisterPlatformDevice(ethernet_node,
				driver->NodeName, driver->DriverName, driver->GetDevice());
		}
		return phy_node && Devsman::AddAddressResource(phy_node, 0, address, 5);
	}

	template<class Config, class PhyConfig>
	static void RegisterConfiguredPhyNode() {
		if constexpr (Config::Enabled && PhyConfig::Driver)
			if (!RegisterPhyNode(PhyConfig::Driver, byte(PhyConfig::Address)))
				plogerro("[ETH] PHY device-tree registration failed");
	}

	template<class Config, class PhyConfig>
	class EthernetRuntime {
		inline static const EthernetPhyDriver* phy_driver = nullptr;
		inline static EthernetPhyLinkInfo applied_link{};
		inline static uint32 last_phy_poll = 0;
		inline static stdsint last_phy_error = 0;
		inline static bool mac_running = false, link_applied = false, initialized = false;

		static DeviceI2cBusRuntime* ResetBusRuntime() {
			const auto name = String::newFormat("i2c-soft@P%c%u-P%c%u",
				(int)PhyConfig::ResetPort, (unsigned)PhyConfig::ResetSclPin,
				(int)PhyConfig::ResetPort, (unsigned)PhyConfig::ResetSdaPin);
			auto* node = Devsman::FindNamedNode(DeviceNodeType::I2cBus, name.reference());
			return Devsman::GetI2cBusRuntime(node);
		}

		static ETHDescriptor* ReceiveDescriptors() {
			return reinterpret_cast<ETHDescriptor*>(Config::DescriptorBase);
		}

		static bool WriteResetExpander(IIC_t& bus, byte value) {
			bus.SendStart(PhyConfig::ResetExpanderAddress);
			if (!bus.getError()) bus.Send(value, true);
			const bool success = !bus.getError();
			bus.SendStop();
			return success;
		}

		static bool ReadResetExpander(IIC_t& bus, byte& value) {
			bus.SendStart();
			static_cast<IIC_t&>(bus).Send(byte((PhyConfig::ResetExpanderAddress << 1) | 1), true);
			if (bus.getError()) {
				bus.SendStop();
				return false;
			}
			value = bus.ReadByte(true, false);
			bus.SendStop();
			return !bus.getError();
		}

		static bool SetResetLevel(DeviceI2cBusRuntime& runtime, bool asserted) {
			DeviceI2cBusLock guard(runtime);
			auto& bus = runtime.Bus();
			byte value = 0;
			// Re-read under the bus lock to preserve concurrent USB power updates.
			if (!ReadResetExpander(bus, value)) {
				plogwarn("[ETH] PHY reset read failed IIC=%u", (unsigned)bus.getError());
				return false;
			}
			Reference_T<byte> bits((pureptr_t)&value);
			bits.setof(PhyConfig::ResetExpanderBit,
				asserted ? PhyConfig::ResetAssertHigh : !PhyConfig::ResetAssertHigh);
			if (!WriteResetExpander(bus, value)) {
				plogwarn("[ETH] PHY reset write failed asserted=%u IIC=%u",
					(unsigned)asserted, (unsigned)bus.getError());
				return false;
			}
			return true;
		}

		static bool WaitResetDelay() {
			if (!PhyConfig::ResetDelayMs) return true;
			auto* thread = Taskman::CurrentTB();
			if (!thread) return false;
			// Round up milliseconds and allow one partial tick so reset timing cannot be shortened.
			const stduint timeout = stduint((uint64(PhyConfig::ResetDelayMs) *
				CONFIG_SysTickFreq + 999) / 1000) + 1;
			const bool restore_interrupts = IC.TryMaskInterrupt();
			thread->Block(ThreadBlock::BlockReason::BR_Resting);
			if (!Systime::AppendThreadWake(timeout, thread->tid)) {
				thread->Unblock(ThreadBlock::BlockReason::BR_Resting);
				if (restore_interrupts) IC.enInterrupt(true);
				plogwarn("[ETH] PHY reset wake timer registration failed");
				return false;
			}
			if (restore_interrupts) IC.enInterrupt(true);
			// ThreadWake resumes this stack without requiring the network message loop.
			Taskman::Schedule(true);
			return true;
		}

		static bool ResetPHY() {
			auto* runtime = ResetBusRuntime();
			if (!runtime || !SetResetLevel(*runtime, true)) return false;
			const bool waited = WaitResetDelay();
			// Release reset even if the assertion wait could not be scheduled.
			if (!SetResetLevel(*runtime, false) || !waited) return false;
			return WaitResetDelay();
		}

		static void ConfigurePins() {
			for (const auto& pin : Config::Pins) {
				GPIO[pin.Port].enClock(true);
				auto& gpio = GPIO[pin.Port][pin.Pin];
				gpio.setMode(GPIOMode::OUT_AF_PushPull, GPIOSpeed::Veryhigh);
				gpio.getParent()[GPIOReg::PULLS].maset(_IMMx2(gpio.getID()), 2, 0);
				gpio._set_alternate(byte(pin.AlternateFunction));
			}
		}

		static void ConfigureDmaMemory() {
			MPU->CTRL &= ~1u;
			MPU->RNR = 5;
			MPU->RBAR = Config::DescriptorBase;
			MPU->RASR = (1u << 0) | (12u << 1) | (1u << 19) | (3u << 24);
			MPU->CTRL |= 1u;
			__DSB();
			__ISB();
		}

		static bool ReadPHY(void* context, byte address, byte reg, uint16& value) {
			uint32 raw = 0;
			const bool success = static_cast<ETH_t*>(context)->ReadPHYRegister(address, reg, &raw);
			value = uint16(raw);
			return success;
		}

		static bool WritePHY(void* context, byte address, byte reg, uint16 value) {
			return static_cast<ETH_t*>(context)->WritePHYRegister(address, reg, value);
		}

		static uint64 TickPHY(void*) {
			return SysTick::getTick();
		}

	public:
		static bool ResetBusReady() {
			if constexpr (!Config::Enabled) return true;
			else return ResetBusRuntime() != nullptr;
		}

		static bool Ready() {
			if constexpr (!Config::Enabled) return false;
			else return initialized;
		}

		static bool Initialize() {
			if constexpr (!Config::Enabled) return false;
			else {
				constexpr stduint count = Config::DescriptorCount;
				static_assert(_ETH_RX_DESC_CNT == count && _ETH_TX_DESC_CNT == count,
					"Update Ethernet DMA memory layout for the selected descriptor counts");
				static_assert(2 * count * sizeof(ETHDescriptor) <= Config::ReceiveBufferBase - Config::DescriptorBase,
					"Ethernet TX descriptors overlap RX buffers");
				static_assert(Config::ReceiveBufferBase + count * Config::ReceiveBufferSize <=
					Config::DescriptorBase + Config::DmaMemorySize, "Ethernet DMA memory region is too small");
				ConfigureDmaMemory();
				ConfigurePins();
				if (!ResetPHY()) {
					plogwarn("[ETH] PHY reset expander transaction failed");
					return false;
				}

				ETHDescriptor* const rx = ReceiveDescriptors();
				ETHConfig_t config{};
				config.mac_addr = const_cast<byte*>(Config::MacAddress);
				config.media_interface = ETHInterface::RMII;
				config.rx_desc = rx;
				config.tx_desc = rx + count;
				config.rx_buff_len = Config::ReceiveBufferSize;
				if (!ETH1.setMode(config)) {
					plogwarn("[ETH] MAC setup failed error=%08X", ETH1.getError());
					return false;
				}
				for (uint32 i = 0; i < count; ++i) {
					auto* buffer = reinterpret_cast<uint8*>(Config::ReceiveBufferBase +
						stduint(i) * Config::ReceiveBufferSize);
					if (!ETH1.setReceiveBuffer(i, buffer)) {
						plogwarn("[ETH] RX buffer setup failed index=%u error=%08X", (unsigned)i, ETH1.getError());
						return false;
					}
				}

				phy_driver = PhyConfig::Driver;
				const EthernetPhyIO phy_io{
					&ETH1,
					ReadPHY,
					WritePHY,
					TickPHY,
				};
				if (!phy_driver || !phy_driver->Initialize ||
					!phy_driver->Initialize(phy_io, PhyConfig::Address)) {
					const stdsint error = phy_driver && phy_driver->GetError
						? phy_driver->GetError() : 0;
					plogwarn("[ETH] PHY %s initialization failed status=%d",
						phy_driver && phy_driver->NodeName ? phy_driver->NodeName : "(unset)", (int)error);
					return false;
				}
				ETH1.setLinkState(Network::LinkState::Unknown);
				initialized = true;
				return true;
			}
		}

		static bool PollLink() {
			if constexpr (!Config::Enabled) return false;
			else {
				if (!initialized || !ETH1.isAble()) return false;
				const uint32 now = uint32(SysTick::getTick());
				const uint32 poll_ticks = maxof(uint32(1), CONFIG_SysTickFreq / 4);
				if (now - last_phy_poll < poll_ticks) return mac_running;
				last_phy_poll = now;
				EthernetPhyLinkInfo link{};
				const bool phy_read = phy_driver && phy_driver->GetLinkInfo &&
					phy_driver->GetLinkInfo(link);
				const stdsint phy_error = phy_read ? 0 :
					(phy_driver && phy_driver->GetError ? phy_driver->GetError() : 0);
				if (phy_error != last_phy_error) {
					if (phy_error) plogwarn("[ETH] PHY status read failed status=%d", (int)phy_error);
					else ploginfo("[ETH] PHY status read recovered");
					last_phy_error = phy_error;
				}
				if (!phy_read) link.State = Network::LinkState::Unknown;
				const bool changed = !link_applied || link.State != applied_link.State ||
					link.SpeedMbps != applied_link.SpeedMbps || link.FullDuplex != applied_link.FullDuplex;
				if (!changed) return mac_running;
				if (mac_running) {
					if (!ETH1.Stop()) return false;
					mac_running = false;
				}
				ETH1.setLinkState(Network::LinkState::Unknown);
				if (link.State == Network::LinkState::Up) {
					ETHMACConfig_t mac_config{};
					if (!ETH1.getMACConfig(&mac_config)) return false;
					mac_config.speed = link.SpeedMbps == 100 ? _ETH_SPEED_100M : _ETH_SPEED_10M;
					mac_config.duplex_mode = link.FullDuplex ? _ETH_FULLDUPLEX_MODE : _ETH_HALFDUPLEX_MODE;
					if (!ETH1.setMACConfig(&mac_config) || !ETH1.Start(IOMethod::Loop)) return false;
					mac_running = true;
					ETH1.setLinkState(Network::LinkState::Up);
					ploginfo("[ETH] link up %u Mbps %s duplex", (unsigned)link.SpeedMbps,
						link.FullDuplex ? "full" : "half");
				}
				else if (link.State == Network::LinkState::Down) {
					ETH1.setLinkState(Network::LinkState::Down);
					ploginfo("[ETH] link down");
				}
				applied_link = link;
				link_applied = true;
				return mac_running;
			}
		}
	};
}

bool EthernetPollLink() {
	return EthernetRuntime<BoardConfig::Ethernet, BoardConfig::EthernetPhy>::PollLink();
}

bool EthernetResetBusReady() {
	if constexpr (!BoardConfig::Ethernet::Enabled) return true;
	else return EthernetRuntime<BoardConfig::Ethernet, BoardConfig::EthernetPhy>::ResetBusReady();
}

#if CONFIG_ENABLE_NETWORK
bool EthernetRegisterLinkDevice() {
	if (!BoardConfig::Ethernet::Enabled) return true;
	if (!EthernetResetBusReady()) return false;
	if (!EthernetRuntime<BoardConfig::Ethernet, BoardConfig::EthernetPhy>::Ready() &&
		!EthernetRuntime<BoardConfig::Ethernet, BoardConfig::EthernetPhy>::Initialize()) {
		plogwarn("[ETH] MAC/PHY initialization failed error=%08X", uni::ETH1.getError());
		return false;
	}
	return Devsman::RegisterLinkDevice(&uni::ETH1);
}
#endif

void R_ETH_INIT() {
	if (BoardConfig::Ethernet::Enabled) uni::ETH1.enClock(true);

	ethernet_node = Devsman::RegisterPlatformDevice("ethernet", "stm32-eth", &uni::ETH1);
	if (!ethernet_node) {
		plogerro("[ETH] device registration failed");
		return;
	}
	ethernet_node->fields.rcc_state = uni::ETH1.isAble()
		? DeviceRccState::Enabled : DeviceRccState::Disabled;

	constexpr uint64 register_size = (uint64(_IMM(uni::ETHReg::DMACMFCR)) + 1) * sizeof(uint32);
	const bool registered = Devsman::AddMemoryResource(ethernet_node, 0, _ETH_BASE, register_size) &&
		Devsman::AddIrqResource(ethernet_node, _IMM(uni::ETH1.getRequest()));
	if (!registered) {
		Devsman::UnregisterDevice(ethernet_node);
		ethernet_node = nullptr;
		plogerro("[ETH] device resources registration failed");
		return;
	}
	RegisterConfiguredPhyNode<BoardConfig::Ethernet, BoardConfig::EthernetPhy>();
}
#endif
