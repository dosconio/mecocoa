// UTF-8 g++ TAB4 LF 
// AllAuthor: @ArinaMgk
// ModuTitle: Generic Physical Timer
// Copyright: Dosconio Mecocoa, BSD 3-Clause License

#include "../../include/mecocoa.hpp"
#if defined(_ARCH_ARM_ProfileA) && __BITS__ == 32 && defined(_MPU_STM32MP13)
#include <cpp/MCU/ST/STM32MP13>
#include <c/driver/interrupt/GIC.h>
#include <c/proctrl/ARM/cortex_a7.h>

extern stduint HSE_VALUE, HSI_VALUE;

namespace {
	uint32 timer_period;

	void timer_tick() {
		// Reload the architectural physical timer before advancing the kernel tick.
		PL1_SetLoadValue(timer_period);
		Systime::OnTick();
	}
}

_ESYM_C void R_GPT_INIT();

__attribute__((section(".init.rmod")))
extern const RMOD_LIST RMOD_LIST_GPT{
	R_GPT_INIT,
	"Timer",
	{}
};

void R_GPT_INIT() {
	// Keep the timer stopped while the clock source and interrupt path are configured.
	const uint32 disabled = 0;
	_ASM volatile("mcr p15, 0, %0, c14, c2, 1\n\tisb" :: "r"(disabled) : "memory");
	// STGENCKSELR selects HSI or HSE as the Generic Timer counter source on MP13.
	const stduint timer_source = RCC[RCCReg::STGENCKSELR].masof(0, 2);
	if (timer_source > 1) {
		plogerro("[GPT] unsupported STGEN clock source %u", (unsigned)timer_source);
		return;
	}
	const uint32 counter_frequency = timer_source == 1 ? HSE_VALUE : HSI_VALUE;
	// CNTP_TVAL is a signed 32-bit interval measured in counter-frequency cycles.
	timer_period = counter_frequency / CONFIG_SysTickFreq;
	if (!timer_period || timer_period > 0x7FFFFFFFu) {
		plogerro("[GPT] invalid timer period %u", (unsigned)timer_period);
		return;
	}
	// CNTFRQ describes the counter rate; it does not change the selected clock.
	__set_CNTFRQ(counter_frequency);
	// Devsman initialized the GIC before invoking this RMOD entry.
	register_interrupt_handler(IRQ_SecurePhyTimer, timer_tick);
	if (IRQ_SetPriority(IRQ_SecurePhyTimer, 0x80) != 0 ||
		IRQ_Enable(IRQ_SecurePhyTimer) != 0) {
		plogerro("[GPT] cannot enable the physical timer interrupt");
		return;
	}
	// Prime the first interval before enabling the physical timer interrupt.
	PL1_SetLoadValue(timer_period);
	const uint32 enabled = 1;
	_ASM volatile("dsb sy\n\tmcr p15, 0, %0, c14, c2, 1\n\tisb" :: "r"(enabled) : "memory");
}


#endif
