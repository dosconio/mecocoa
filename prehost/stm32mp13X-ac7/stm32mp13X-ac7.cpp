#include <cpp/MCU/ST/STM32MP13>
#include <c/driver/RCC/RCC-registers.hpp>
#include <c/msgface.h>
#include "openedv-loader/metutor.h"
#include "../../include/mecocoa.hpp"
#include <c/driver/UART.h>

void try_mecocoa(stduint eax, byte* ebx)
{
	// 实现了哪些内容就取消注释：
	// 都实现之后 删除这个函数、转而使用 prehost的版本
	
	// _call_serious = kernel_fail;
	//
	if (!Memory::initialize(eax, ebx)) erro();
	// Consman::Initialize();// located here, for  INT-10H may influence PIC
	// Cache_t::Initialize();
	// Filesys::Initialize();
	// Systime::Initialize();
	// Taskman::Initialize();
	// Check(Devsman::Initialize);
	// Syscall::Initialize();
	// Coreman::Initialize();// Multicore:
	// Virtman::Initialize();


	// // Service
	// Taskman::Create((void*)&serv_task_loop, RING_M)->main_thread->name.reset(StrHeap("serv_task_loop"));
	// Taskman::Create((void*)&serv_cons_loop, RING_M)->main_thread->name.reset(StrHeap("serv_cons_loop"));
	// Taskman::Create((void*)&serv_graf_loop, RING_M)->main_thread->name.reset(StrHeap("serv_graf_loop"));
	// Taskman::Create((void*)&serv_file_loop, RING_M)->main_thread->name.reset(StrHeap("serv_file_loop"));
	// Taskman::Create((void*)&serv_devs_loop, RING_M)->main_thread->name.reset(StrHeap("serv_devs_loop"));
	// //
	// #if CONFIG_ENABLE_DISTRIBUTED
	// Taskman::Create((void*)&serv_dist_loop, RING_M)->main_thread->name.reset(StrHeap("serv_dist_loop"));
	// #endif
	// #if CONFIG_ENABLE_NETWORK
	// Taskman::Create((void*)&serv_netw_loop, RING_M)->main_thread->name.reset(StrHeap("serv_netw_loop"));
	// #endif
	// #if CONFIG_ENABLE_USB
	// Taskman::Create((void*)&serv_usb_loop, RING_M)->main_thread->name.reset(StrHeap("serv_usb_loop"));
	// #endif
	// #if CONFIG_ENABLE_AUDIOSYS
	// Taskman::Create((void*)&serv_dev_audio_loop, RING_M)->main_thread->name.reset(StrHeap("serv_dev_audio_loop"));
	// #endif
	
	// IC.enInterrupt();
	
}

int main() {
	try_mecocoa(0,0);
	loop {
		LED.Toggle();
		SysDelay(100);
	}
}

void erro(const char*) {
	loop {
		LED.Toggle();
		SysDelay(1000);
	}
}

// TEMP:

uni::OstreamTrait *con0_out = &XART4;
stduint Taskman::PCU_CORES = 0;
InterruptControl IC(0);
ThreadBlock* PCU_CORES_current_thread[PCU_CORES_MAX];

void WaitForFileUserCopies() {}

void ThreadBlock::Block(BlockReason reason) {}
void ThreadBlock::Unblock(BlockReason reason) {}

ProcessCredentials Userman::GetCredentials(ProcessBlock& process) {
	ProcessCredentials temp;
	return temp;
}
int Filesys::Close(vfs_file* file) { return -1; }
int Filesys::ClearSetIdForWrite(vfs_inode* inode) { return -1; }
int Filesys::Read(vfs_file* file, void* buf, stduint count) { return -1; }
int Filesys::GetErrorNumber(FilesysError error) { return -1; }

stduint Taskman::getID() { return 0; }
void Taskman::SleepAndRelease(Spinlock* lk){}
auto Taskman::Schedule(bool omit_slice)->decltype(Schedule()) { }

void dump_lock(OstreamTrait& com1) {}

namespace uni {
	Mutex vfs_lock;

	void UpdateInodeTimesUnlocked(vfs_inode* inode, uint32 fields, bool persist) {}
	void CommitInodeTimesUnlocked(vfs_inode* inode) {}
}



