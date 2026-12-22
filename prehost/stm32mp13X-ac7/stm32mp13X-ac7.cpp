#include <cpp/MCU/ST/STM32MP13>
#include <c/driver/RCC/RCC-registers.hpp>
#include <c/msgface.h>
#include "openedv-loader/metutor.h"
#include "../../include/mecocoa.hpp"
#include "../../include/sysinfo.hpp"
#include <c/driver/UART.h>
#include <c/driver/interrupt/GIC.h>
#include <c/proctrl/ARM/cortex_a7.h>

extern "C" void register_interrupt_handler(stduint irq_id, Handler_t handler);
extern stduint HSE_VALUE, HSI_VALUE;

namespace {
	// IRQ_Entry saves the interrupted state and runs the scheduler on the task's SVC stack.
	alignas(8) byte boot_svc_stack[0x10000];
	uint32 timer_period;

	void timer_tick() {
		// Rearm the timer before timekeeping; IRQ_Entry sends EOI before scheduling.
		PL1_SetLoadValue(timer_period);
		Systime::OnTick();
	}
}

void try_mecocoa(stduint eax, byte* ebx)
{
	// 实现了哪些内容就取消注释：
	// 都实现之后 删除这个函数、转而使用 prehost的版本
	
	// _call_serious = kernel_fail;
	//
	if (!Memory::initialize(eax, ebx)) erro();
	Consman::Initialize();// located here, for  INT-10H may influence PIC
	// Cache_t::Initialize();
	Filesys::Initialize();
	Systime::Initialize();
	Taskman::Initialize();
	// Check(Devsman::Initialize);
	// Syscall::Initialize();
	Coreman::Initialize();// Multicore:
	Virtman::Initialize();


	// // Service
	Taskman::Create((void*)&serv_task_loop, RING_M)->main_thread->name.reset(StrHeap("serv_task_loop"));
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

void test() {
	loop {
		XART4.OutChar('A');
		SysDelay_ms(1000);// Busy wait: switching must come from timer IRQs, not a voluntary yield.
	}
}

int main() {
	// Keep IRQ/FIQ masked during setup, but allow asynchronous aborts.
	_ASM volatile("cpsid if\n\tcpsie a\n\tisb" ::: "memory");
	con0_out = &XART4;
	try_mecocoa(0,0);
	// ARM ARM DDI 0406C: CPSR.M=0x1F is System mode; SVC mode has a separate banked SP.
	stduint mode;
	_ASM volatile("mrs %0, cpsr" : "=r"(mode));
	if ((mode & 0x1Fu) != RING_M) erro();
	// Set only the banked SVC SP (mode 0x13), then return to the unchanged System stack.
	_ASM volatile(
		"cps #0x13\n\t"
		"mov sp, %0\n\t"
		"cps #0x1f\n\t"
		"isb"
		:: "l"(_IMM(boot_svc_stack + sizeof(boot_svc_stack))) : "memory");
	// Enqueue the UART task; it starts when an interrupt causes the scheduler to select it.
	if (!Taskman::Create((void*)&test, RING_M)) erro();

	// ARM ARM DDI 0406C: p15,c14,c2,1 is CNTP_CTL; ENABLE=0 stops the physical timer.
	const uint32 disabled = 0;
	_ASM volatile("mcr p15, 0, %0, c14, c2, 1\n\tisb" :: "r"(disabled) : "memory");
	// RM0475 RCC_STGENCKSELR: use the existing HSI/HSE source without changing its clock.
	const stduint timer_source = RCC[RCCReg::STGENCKSELR].masof(0, 2);
	if (timer_source > 1) erro();
	const uint32 counter_frequency = timer_source == 1 ? HSE_VALUE : HSI_VALUE;
	// CNTP_TVAL is a signed 32-bit interval, measured in physical counter cycles.
	timer_period = counter_frequency / CONFIG_SysTickFreq;
	if (!timer_period || timer_period > 0x7FFFFFFFu) erro();
	// CNTFRQ records the counter frequency; writing it does not change the hardware clock.
	__set_CNTFRQ(counter_frequency);
	// Initialize the whole GIC before installing IRQs; this resets other IRQ configurations too.
	if (IRQ_Initialize() != 0) erro();
	register_interrupt_handler(IRQ_SecurePhyTimer, timer_tick);
	if (IRQ_SetPriority(IRQ_SecurePhyTimer, 0x80) != 0) erro();
	if (IRQ_Enable(IRQ_SecurePhyTimer) != 0) erro();
	PL1_SetLoadValue(timer_period);
	// CNTP_CTL: ENABLE=1, IMASK=0; open CPU IRQs only after GIC setup and the first reload.
	const uint32 enabled = 1;
	_ASM volatile("dsb sy\n\tmcr p15, 0, %0, c14, c2, 1\n\tisb" :: "r"(enabled) : "memory");
	IC.enInterrupt();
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

Dchain vttys;
Dnode* default_vtty = nullptr;
InterruptControl IC(0);

// Temporary bindings for console, GUI and device services absent from the LED/UART test.
Mutex console_waiters_mutex;

void CleanupPwcallThreadInterrupts(stduint) {}
void CleanupPwcallProcessHandles(stduint) {}
void QueueGuiCleanupForProcess(ProcessBlock*) {}

bool Sysinfo::echo_applife_trace() {
	return false;
}

String Sysinfo::GetHostName() {
	return String("localhost");
}

// ELF images and process file descriptors are not supported by this bring-up test.
ProcessBlock* Taskman_CreateELF_File(uni::BlockTrait*, uni::vfs_file*, byte,
	const ProcessCredentials&, ELFLoadInfo*) {
	return nullptr;
}

stdsint ProcessBlock::Open(rostr, int, stduint, int) {
	return -1;
}

// No file descriptors are opened by this test; do not report an unsupported close as successful.
bool ProcessBlock::Close(int) {
	return false;
}

ProcFiles::~ProcFiles() {
	Filesys::ReleaseInode(cwd_inode);
}


void WaitForFileUserCopies() {}

ProcessCredentials Userman::GetCredentials(ProcessBlock& process) {
	ProcessCredentials temp;
	return temp;
}

// Credential transitions are not exercised by the kernel-only LED/UART test.
ProcessCreationContext Userman::GetCreationContext(ProcessBlock&) {
	return {};
}

void Userman::InheritCredentials(ProcessBlock&, ProcessBlock&) {}
void Userman::InitializeCredentials(ProcessBlock&, const ProcessCredentials&) {}
void Userman::InitializeCreationMask(ProcessBlock&, uint32) {}
void Userman::CommitExecCredentials(ProcessBlock&, const ProcessCredentials&) {}

bool Userman::HasGroup(const ProcessCredentials& credentials, uint32 gid) {
	return false;
}

DeviceNode* Devsman::Root() {
	return nullptr;
}

const char* Devsman::GetDevAlias(const DeviceNode* node) {
	return nullptr;
}

DeviceNode* Devsman::FindByDevAlias(const char* alias) {
	return nullptr;
}

stdsint Devsman::Read(DeviceNode* node, void* buf, stduint count, stduint idx, stduint flags) {
	return -1;
}

stdsint Devsman::Send(DeviceNode* node, const void* buf, stduint count, stduint idx, stduint flags) {
	return -1;
}

stdsint Devsman::Ctrl(DeviceNode* node, stduint cmd, void* args, stduint flags) {
	return -1;
}


void LayerManager2::Update(SheetTrait* who, const Rectangle& rect) {}
void LayerManager2::setCursorType(uni::CursorType type) {}

void dump_lock(OstreamTrait& com1) {}

extern "C" stduint sys_kill(stduint pid, int sig, stduint tid) {
	return stduint(-1);
}


void Coreman::Initialize() {}
bool Virtman::Initialize() { return false; }
