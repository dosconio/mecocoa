#define _STYLE_RUST
#include <cpp/MCU/ST/STM32MP13>
#include <c/msgface.h>
#include "boards/mp135-openedv/unicfg.hpp"
#include "../../include/mecocoa.hpp"
#include "../../include/sysinfo.hpp"
#include <c/driver/UART.h>

void sysinfo_classic(OstreamTrait& output, byte function);
void dump_processors(OstreamTrait& output);

namespace {
	auto& status_led = uni::GPIO[BoardConfig::Gpio::StatusLed::Port][BoardConfig::Gpio::StatusLed::Pin];
	auto& key = uni::GPIO[BoardConfig::Gpio::Key::Port][BoardConfig::Gpio::Key::Pin];

	void KeyInterrupt() {
		sysinfo_classic(XART4, 'w');
		dump_processors(XART4);
		sysinfo_classic(XART4, 'f');
		sysinfo_classic(XART4, 'H');
	}
}

static void BoardInitialize() {
	status_led.setMode(BoardConfig::Gpio::StatusLed::Mode);
	key.setMode(BoardConfig::Gpio::Key::Mode).setPull(BoardConfig::Gpio::Key::PullUp);
	key.setMode(BoardConfig::Gpio::Key::Edge);
	key.setInterrupt(KeyInterrupt);
	key.enInterrupt();
}

namespace {
	bool cot_started = false;

	void StartCotFromSD(void*, ...) {
		if (cot_started) return;
		const auto& root = Filesys::GetSystemRuntimeRootPath();
		if (!root.getByteCount()) {
			Systime::AppendDeferredCallback(CONFIG_SysTickFreq, 0, (_tocall_ft)StartCotFromSD);
			return;
		}
		const auto path = String::newFormat("%s/apps/cot", root.reference());
		auto* process = Taskman::CreateFile(path.reference(), RING_U, Task_Kernel, nullptr, false);
		if (!process) {
			plogwarn("[MP13] failed to load %s", path.reference());
			Systime::AppendDeferredCallback(CONFIG_SysTickFreq, 0, (_tocall_ft)StartCotFromSD);
			return;
		}
		if (!process->OpenStandards(DefaultVTTY())) {
			Taskman::DiscardUnstartedProcess(process);
			plogwarn("[MP13] failed to bind cot standard streams");
			Systime::AppendDeferredCallback(CONFIG_SysTickFreq, 0, (_tocall_ft)StartCotFromSD);
			return;
		}
		process->main_thread->name.reset(StrHeap("cot"));
		Taskman::Append(process);
		Taskman::AppendThread(process->main_thread);
		cot_started = true;
	}
}

// Keep this small entry within one page without changing the linker script.
__attribute__((aligned(4096), noinline, noclone, no_stack_protector))
void test() {
	register stduint callid _ASM("r0");
	register stduint arg1 _ASM("r1");
	register stduint arg2 _ASM("r2");
	register stduint arg3 _ASM("r3");
	stduint state;
	// ARM ARM DDI 0406C: MRS reads CPSR; User mode is RING_U and CPSR.I=0 permits IRQs.
	_ASM volatile("mrs %0, cpsr" : "=r"(state));
	loop {
		callid = stduint(syscall_t::OUTC);
		arg1 = (state & 0x9Fu) == RING_U ? 'A' : '!';
		arg2 = arg3 = 0;
		// SVC enters the existing kernel dispatcher; r0 carries the result back to User mode.
		_ASM volatile("svc #0" : "+r"(callid), "+r"(arg1), "+r"(arg2), "+r"(arg3)
			:: "cc", "memory");
		if (stdsint(callid) != 0) loop _ASM volatile("nop");
		callid = stduint(syscall_t::TIME);
		arg1 = 1;// Milliseconds; no direct access to the kernel tick or timer registers.
		arg2 = arg3 = 0;
		_ASM volatile("svc #0" : "+r"(callid), "+r"(arg1), "+r"(arg2), "+r"(arg3)
			:: "cc", "memory");
		const stduint begin = callid;
		do {
			callid = stduint(syscall_t::TIME);
			arg1 = 1;
			arg2 = arg3 = 0;
			_ASM volatile("svc #0" : "+r"(callid), "+r"(arg1), "+r"(arg2), "+r"(arg3)
				:: "cc", "memory");
		} while (stduint(callid - begin) < 1000);// Busy wait keeps timer-IRQ preemption under test.
	}
}

int main() {
	// Keep IRQ/FIQ masked during setup, but allow asynchronous aborts.
	_ASM volatile("cpsid if\n\tcpsie a\n\tisb" ::: "memory");
	con0_out = &XART4;
	BoardInitialize();
	mecocoa(0,0);
	Systime::AppendDeferredCallback(10, 0, (_tocall_ft)StartCotFromSD);

	// The bootstrap task keeps blinking while timer IRQs preempt it to run the UART task.
	loop {
		status_led.Toggle();
		SysDelay_ms(100);
	}
}

void erro(const char*) {
	loop {
		status_led.Toggle();
		SysDelay(1000);
	}
}

// TEMP:

// Temporary bindings for GUI and device services absent from the LED/UART test.
void CleanupPwcallThreadInterrupts(stduint) {}
void CleanupPwcallProcessHandles(stduint) {}


void Coreman::Initialize() {}
bool Virtman::Initialize() { return false; }
