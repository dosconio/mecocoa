#define _STYLE_RUST
#include <cpp/MCU/ST/STM32MP13>
#include <c/msgface.h>
#include "openedv-loader/metutor.h"
#include "../../include/mecocoa.hpp"
#include "../../include/sysinfo.hpp"
#include <c/driver/UART.h>

void test() {
	loop {
		// This kernel task uses the existing dispatcher; user programs enter through SVC.
		if (stdsint(syscall(syscall_t::OUTC, 'A', 0, 0)) != 0) erro();
		SysDelay_ms(1000);// Busy wait: switching must come from timer IRQs, not a voluntary yield.
	}
}

int main() {
	// Keep IRQ/FIQ masked during setup, but allow asynchronous aborts.
	_ASM volatile("cpsid if\n\tcpsie a\n\tisb" ::: "memory");
	con0_out = &XART4;
	mecocoa(0,0);
	// Bind the UART TTY before publishing the test task to the scheduler.
	auto* tty = SerialMainUART().GetVTTY();
	if (!tty) erro();
	auto* process = Taskman::Create((void*)&test, RING_M, false);
	if (!process) erro();
	{
		auto focus = process->focus_tty.Lock();
		*focus = tty;
	}
	Taskman::Append(process);
	Taskman::AppendThread(process->main_thread);

	// The bootstrap task keeps blinking while timer IRQs preempt it to run the UART task.
	loop {
		LED.Toggle();
		SysDelay_ms(100);
	}
}

void erro(const char*) {
	loop {
		LED.Toggle();
		SysDelay(1000);
	}
}

// TEMP:

// Temporary bindings for GUI and device services absent from the LED/UART test.
void CleanupPwcallThreadInterrupts(stduint) {}
void CleanupPwcallProcessHandles(stduint) {}

// ELF images and process file descriptors are not supported by this bring-up test.
ProcessBlock* Taskman_CreateELF_File(uni::BlockTrait*, uni::vfs_file*, byte,
	const ProcessCredentials&, ELFLoadInfo*) {
	return nullptr;
}



// No file descriptors are opened by this test; do not report an unsupported close as successful.

void WaitForFileUserCopies() {}


void Coreman::Initialize() {}
bool Virtman::Initialize() { return false; }
