// UTF-8 g++ TAB4 LF
// AllAuthor: @dosconio, @ArinaMgk
// ModuTitle: Mecocoa
// Copyright: Dosconio Mecocoa, BSD 3-Clause License
#include "../include/mecocoa.hpp"
#include "../include/sysinfo.hpp"
#include <cpp/Device/Cache>

void Check(bool(*func)()) {
	if (func()) return;
	// IC.enInterrupt(false);
	loop HALT();
}

void mecocoa(stduint eax, byte* ebx)
{
	#if defined _UEFI && _MCCA == 0x8664
	stduint rsp;
	_ASM("mov %%rsp, %0" : "=r"(rsp));// x64 only
	#endif
	_call_serious = kernel_fail;
	//
	if (!Memory::initialize(eax, ebx)) erro();
	Consman::Initialize();// located here, for  INT-10H may influence PIC
	Cache_t::Initialize();
	Filesys::Initialize();
	Systime::Initialize();
	Taskman::Initialize();
	Check(Devsman::Initialize);
	Syscall::Initialize();
	Coreman::Initialize();// Multicore:
	Virtman::Initialize();

	#if defined _UEFI && _MCCA == 0x8664
	ploginfo("Ciallo %lf, rsp=%[x]", 2025.09, rsp);
	#endif
	#if (_MCCA & 0xFF00) == 0x8600
	mecfetch();
	__asm("ud2");
	#endif

	// Service
	Taskman::Create((void*)&serv_task_loop, RING_M)->main_thread->name.reset(StrHeap("serv_task_loop"));
	Taskman::Create((void*)&serv_cons_loop, RING_M)->main_thread->name.reset(StrHeap("serv_cons_loop"));
	Taskman::Create((void*)&serv_graf_loop, RING_M)->main_thread->name.reset(StrHeap("serv_graf_loop"));
	Taskman::Create((void*)&serv_file_loop, RING_M)->main_thread->name.reset(StrHeap("serv_file_loop"));
	Taskman::Create((void*)&serv_devs_loop, RING_M)->main_thread->name.reset(StrHeap("serv_devs_loop"));
	//
	#if CONFIG_ENABLE_DISTRIBUTED
	Taskman::Create((void*)&serv_dist_loop, RING_M)->main_thread->name.reset(StrHeap("serv_dist_loop"));
	#endif
	#if CONFIG_ENABLE_NETWORK
	Taskman::Create((void*)&serv_netw_loop, RING_M)->main_thread->name.reset(StrHeap("serv_netw_loop"));
	#endif
	#if CONFIG_ENABLE_USB
	Taskman::Create((void*)&serv_usb_loop, RING_M)->main_thread->name.reset(StrHeap("serv_usb_loop"));
	#endif
	#if CONFIG_ENABLE_AUDIOSYS
	Taskman::Create((void*)&serv_dev_audio_loop, RING_M)->main_thread->name.reset(StrHeap("serv_dev_audio_loop"));
	#endif
	
	IC.enInterrupt();
	
	// loop { }
}
