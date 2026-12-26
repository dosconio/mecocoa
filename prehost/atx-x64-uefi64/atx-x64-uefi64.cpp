// ASCII g++ TAB4 CRLF
// Attribute: Arch(AMD64)
// AllAuthor: @ArinaMgk
// ModuTitle: Kernel
// Copyright: Dosconio Mecocoa, BSD 3-Clause License
#include "../../include/mecocoa.hpp"
#include "c/driver/UART.h"
#include <c/format/filesys/FAT.h>
#include <cpp/Device/Cache>

alignas(16) byte kernel_stack[1024 * 1024];

UefiData uefi_data;



// TEMP BEG
#ifdef _UEFI
#ifndef _UEFI_AUFDBG
inline static void ScreenLogAttach() {}
inline static void ScreenLogToLayer() {}
#else
extern "C" void ScreenLogAttach();
extern "C" void ScreenLogToLayer();
#endif
#endif
// TEMP END

bool R_COM1_ENTO();
// ---- Kernel

#define Systime SysTimer
extern "C" //__attribute__((ms_abi))
void mecocoa0(const UefiData& uefi_data_ref)
{
	uefi_data = uefi_data_ref;

	R_COM1_ENTO();

	mecocoa('UEFI', (byte*)(&uefi_data.memory_map));

	// try priority_queue Dchain
	// SysTimer::Append(250, 1);
	// SysTimer::Append(100, 0);

	// global_layman.Lock()->lazy_update = _GUI_DOUBLE_BUFFER;// Only enable lazy mode if double buffering is enabled
	// IC.enInterrupt(true);
	loop {
		Taskman::Schedule(true);
		Taskman::Halt();
	}
}
