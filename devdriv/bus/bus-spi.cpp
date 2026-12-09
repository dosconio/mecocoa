// UTF-8 CPP-ISO11 TAB4 LF
// AllAuthor: @ArinaMgk
// ModuTitle: Hardware Serial Peripheral Interface Bus Binding
// Copyright: Dosconio Mecocoa, BSD 3-Clause License
#include "../../include/mecocoa.hpp"

#if defined(_MCU_STM32H7x)
#include <c/driver/SPI.h>

_ESYM_C void R_SPI_INIT();

__attribute__((section(".init.rmod")))
extern const RMOD_LIST RMOD_LIST_SPI{
	R_SPI_INIT,
	"SPI",
	{}
};

namespace {
	// Enumeration borrows existing hardware objects; it must not configure pins, clocks, SPI or I2S mode.
	bool RegisterSpiBus(uni::SPI_HARD& spi) {
		const auto address = spi.getAddress();
		const auto request = spi.getRequest();
		if (!address || request == uni::Request_None) return false;
		const auto name = uni::String::newFormat("spi-hard@%u", (unsigned)spi.getID());
		bool created = false;
		auto* node = Devsman::RegisterBus(DeviceBusType::SPI, DeviceNodeType::SpiBus,
			name.reference(), nullptr, "spi-hard", &spi, &created);
		if (!node) return false;
		// Started denotes the bus binding; RCC may remain disabled, exactly as for enumerated UART buses.
		node->fields.rcc_state = spi.isAble() ? DeviceRccState::Enabled : DeviceRccState::Disabled;
		if (!created) return true;
		const uint64 register_size = uint64(_IMM(uni::SPIReg::I2SCFGR)) + sizeof(uint32);
		const bool ready = Devsman::AddMemoryResource(node, 0, address, register_size) &&
			Devsman::AddIrqResource(node, uint64(_IMM(request)));
		if (!ready && !Devsman::UnregisterBus(node))
			plogwarn("[SPI] cannot remove incomplete bus: %s", name.reference());
		return ready;
	}

	// Six pointers live in read-only static storage; nodes/resources are allocated by Devsman.
	uni::SPI_HARD* const hardware_ports[] = {
		&uni::SPI1, &uni::SPI2, &uni::SPI3,
		&uni::SPI4, &uni::SPI5, &uni::SPI6
	};
}

void R_SPI_INIT() {
	for (stduint index = 0; index < numsof(hardware_ports); ++index) {
		auto& spi = *hardware_ports[index];
		// Device-tree mutation follows the same serialization as RegisterXarts().
		const bool restore_interrupts = IC.TryMaskInterrupt();
		const bool ready = RegisterSpiBus(spi);
		if (restore_interrupts) IC.enInterrupt(true);
		if (!ready) plogwarn("[SPI] SPI%u bus registration failed", (unsigned)spi.getID());
	}
}
#endif
