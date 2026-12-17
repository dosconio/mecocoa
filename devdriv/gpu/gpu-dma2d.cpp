// ASCII CPP-ISO11 TAB4 LF
// ModuTitle: STM32H7 DMA2D Graphic Processing Device
// Copyright: Dosconio Mecocoa, BSD 3-Clause License

#include "../../include/mecocoa.hpp"

#if defined(_MCU_STM32H7x) && ((_MCCA & 0xFFFF) == 0x2032)
#include <cpp/Device/GPU>
#include <cpp/Device/RCC/RCC>

_ESYM_C void R_DMA2D_INIT();

__attribute__((section(".init.rmod")))
extern const RMOD_LIST RMOD_LIST_DMA2D{
	R_DMA2D_INIT,
	"DMA2D",
	{}
};

namespace {
	constexpr stduint dma2d_register_size = (_IMM(uni::DMA2DReg::AMTCR) + 1) * sizeof(uint32);
	bool dma2d_initialized = false;
}

void R_DMA2D_INIT() {
	if (dma2d_initialized) return;
	// RCC_AHB3ENR.DMA2DEN is bit 4, matching UniSYM DMA2D_t::enClock().
	if (!uni::DMA2D.enClock() || !uni::RCC[uni::RCCReg::AHB3ENR].bitof(4)) {
		plogerro("[DMA2D] clock initialization failed");
		return;
	}

	auto* node = Devsman::RegisterPlatformDevice("dma2d", "stm32-dma2d", &uni::DMA2D);
	if (!node) {
		plogerro("[DMA2D] device registration failed");
		return;
	}
	node->fields.rcc_state = DeviceRccState::Enabled;
	if (!Devsman::AddMemoryResource(node, 0, _DMA2D_ADDR, dma2d_register_size)) {
		plogerro("[DMA2D] MMIO registration failed");
		if (!Devsman::UnregisterDevice(node)) plogerro("[DMA2D] device rollback failed");
		return;
	}
	// Publish the interface only after its device resources have been registered.
	if (!Devsman::RegisterGraphicProcess(node, uni::DMA2D)) {
		plogerro("[DMA2D] graphic processing registration failed");
		if (!Devsman::UnregisterDevice(node)) plogerro("[DMA2D] device rollback failed");
		return;
	}
	dma2d_initialized = true;
	ploginfo("[DMA2D] graphic processing device registered");
}

#endif
