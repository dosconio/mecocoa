// UTF-8 g++ TAB4 LF
// AllAuthor: @dosconio, @ArinaMgk
// ModuTitle: Demonstration - ELF32-C++ x86 Bare-Metal
// Copyright: Dosconio Mecocoa, BSD 3-Clause License
#include "../../include/mecocoa.hpp"
#include "c/driver/UART.h"

extern uint32 _start_eax, _start_ebx;
bool R_COM1_ENTO();

_sign_entry() {
	R_COM1_ENTO();// early UART
	mecocoa(_start_eax, (byte*)_start_ebx);
	// syscall(syscall_t::OUTC, 'O', 0);
	// Console.OutFormat("hayouuu~!\n\r\a");

	// mempool0.dump_available();

	loop Taskman::Halt();
}
