// ASCII g++ TAB4 LF
// AllAuthor: @ArinaMgk
// Copyright: Dosconio Mecocoa, BSD 3-Clause License
#include "../include/mecocoa.hpp"
#include "../include/sysinfo.hpp"
#include "../include/devsman-storage.hpp"
#include <c/format/ELF.h>
#include <c/driver/keyboard.h>
#if defined(_ARCH_ARM_ProfileM)
extern "C" int _in_svc_handler();// defined in the prehost main.cpp: nonzero while an SVCall is being handled
#endif
#if _MCCA == 0x8632
#include <c/proctrl/IAx86_64.msr.h>
#endif


PERCORE* Taskman::PCU_CORES_PERCORE[PCU_CORES_MAX] = {};

#if (_MCCA & 0xFF00) == 0x8600
extern "C" PERCORE* C_PCU_CORES_PERCORE[PCU_CORES_MAX]; // exported for assembly use
PERCORE* C_PCU_CORES_PERCORE[PCU_CORES_MAX] = {};       // exported for assembly use
extern "C" uint32 C_SegTSS0;                            // exported for assembly use
uint32 C_SegTSS0 = SegTSS0;

uint32 g_lapicid_to_coreid[LAPIC_ID_MAP_SIZE] = {};
extern "C" {
	uni::Atomic<uint32> g_core_id_map_count = 0;
}
#if _MCCA == 0x8632
uint32 ap_lapicid_to_coreid[LAPIC_ID_MAP_SIZE] = {};
stduint ap_higher_stack_tops[PCU_CORES_MAX] = {};
stduint ap_ring3_iret_stack_tops[PCU_CORES_MAX] = {};
volatile uint32 ap_resched_ipi_hits[PCU_CORES_MAX] = {};
volatile uint32 ap_ring3_iret_guard_hits = 0;
volatile uint32 ap_ring3_iret_last_lapicid = 0;
volatile uint32 ap_ring3_iret_last_coreid = 0;
static bool g_enable_ap_scheduling = true;
#endif
#endif
#ifdef _ARC_x86 // x86:
#endif

Dchain Taskman::chain = {nullptr}; // { DnodeHeapFreeSimple };// ordered by pid
stduint Taskman::min_available_pid;// in chain
Dnode* Taskman::min_available_left;;

stduint Taskman::PCU_CORES = 0;
stduint Taskman::min_available_tid = 0;
Dchain Taskman::thchain = { nullptr };
// Dnode* Taskman::min_available_thleft = nullptr;


Taskman::ReadyQueue Taskman::priority_queues[32] = {};
Taskman::ReadyQueue Taskman::expired_queues[32] = {};
unsigned int Taskman::ready_bitmap = 0;
unsigned int Taskman::expired_bitmap = 0;
Spinlock scheduler_lock;

static void ReleaseSchedulerLockForSwitch() {
	scheduler_lock.cpu_id = -1;
	scheduler_lock.locked.store(0, uni::MemoryOrder_Release);
}

void Taskman::Halt() {
	#if (_MCCA & 0xFF00) == 0x1000
	// The RISC-V kernel runs in M-mode; getInterrupt() reads the S-mode enable.
	stduint status;
	_ASM volatile("csrrc %0, mstatus, %1" : "=r"(status) : "r"(stduint(_MSTATUS_MIE)) : "memory");
	const bool old_if = (status & _MSTATUS_MIE) != 0;
	#else
	const bool old_if = IC.TryMaskInterrupt();
	#endif
	if (!old_if) return;
	#if CONFIG_DEBUG_CPUSUSAGE
	scheduler_lock.Acquire();
	Sysinfo::RecordCpuSwitch(getID(), true);
	scheduler_lock.Release(false);
	#endif

	#if (_MCCA & 0xFF00) == 0x8600
	// Intel SDM, STI: the interrupt shadow covers HLT; no lock is held while sleeping.
	_ASM volatile("sti; hlt; cli" ::: "memory");
	#elif (_MCCA & 0xFF00) == 0x1000
	// RISC-V Privileged ISA, WFI: wakeup ignores global MIE for locally enabled interrupts.
	_ASM volatile("wfi" ::: "memory");
	_ASM volatile("csrs mstatus, %0" :: "r"(stduint(_MSTATUS_MIE)) : "memory");
	#elif (_MCCA & 0xFF00) == 0x2000
	// Arm ARM, WFI: mask IRQ delivery until wakeup so the interrupt cannot be consumed beforehand.
	_ASM volatile("dsb sy\n\twfi\n\tisb" ::: "memory");
	IC.enInterrupt(true);
	#else
	IC.enInterrupt(true);
	HALT();
	#endif

	#if CONFIG_DEBUG_CPUSUSAGE
	scheduler_lock.Acquire();
	const stduint cpuid = getID();// The waiting thread may have migrated while handling an interrupt.
	Sysinfo::RecordCpuSwitch(cpuid, current_thread(cpuid) == idle_thread(cpuid));
	scheduler_lock.Release(false);
	#endif
	#if (_MCCA & 0xFF00) == 0x1000
	_ASM volatile("csrs mstatus, %0" :: "r"(stduint(_MSTATUS_MIE)) : "memory");
	#else
	IC.enInterrupt(true);
	#endif
}

#if defined(_ARCH_ARM_ProfileM)
static ThreadBlock* cortexm_retired_threads = nullptr;
#endif


#if _MCCA == 0x8632
static bool ThreadHasSchedulableKernelStackMetadata(const ThreadBlock* th) {
	return th && th->stack_levladdr && th->stack_size;
}

static void RequireSchedulableKernelStackMetadata(const ThreadBlock* th, rostr where) {
	if (ThreadHasSchedulableKernelStackMetadata(th)) return;
	printlog(_LOG_FATAL,
		"[STACKMETA] %s invalid tid=%u pid=%u state=%u lev=%[x] line=%[x] size=%u proc=%u",
		where,
		th ? th->tid : ~_IMM0,
		th && th->parent_process ? th->parent_process->pid : ~_IMM0,
		th ? _IMM(th->state) : ~_IMM0,
		th ? th->stack_levladdr : nullptr,
		th ? th->stack_lineaddr : nullptr,
		th ? th->stack_size : 0,
		th ? th->processor_id : ~_IMM0);
}

static void BindCurrentKernelEntryStack(ThreadBlock* th, stduint cpuid) {
	if (!th) return;
	auto percore = Taskman::PCU_CORES_PERCORE[cpuid];
	if (!percore) return;
	RequireSchedulableKernelStackMetadata(th, "BindCurrentKernelEntryStack");
	percore->current_thread = th;
	
	percore->kernel_stack = _IMM(th->stack_levladdr) + th->stack_size - 0x10;
	percore->tss.ESP0 = GetCoreTransitionStackTop(cpuid);
	percore->tss.SS0 = SegData;
}

static bool InitializeLocalApicOnAp() {
	if (!Devs::x86_set_local_apic_mode(IC.getType())) return false;

	IC.WriteLAPIC(0xF0, 0x1FF);
	const uint32 mask = 0x10000;
	IC.WriteLAPIC(0x320, mask);
	IC.WriteLAPIC(0x350, mask);
	IC.WriteLAPIC(0x360, mask);
	IC.WriteLAPIC(0x370, mask);
	IC.SendEOI();
	return true;
}

static void HandleTLBShootdownIPI() {
	Memory::HandleTLBShootdownIPI();
	IC.SendEOI();
}

static void HandleRescheduleIPI() {
	stduint cpuid = Taskman::getID();
	if (cpuid < Taskman::PCU_CORES) ap_resched_ipi_hits[cpuid]++;
	IC.SendEOI();
	if (g_enable_ap_scheduling) {
		Taskman::Schedule(true);
	}
}

static void HandleWakeIPI() {
	IC.SendEOI();
}

static bool WakeThreadOnRecordedCpu(ThreadBlock* th) {
	if (!th) return false;
	const stduint target_cpu = th->processor_id;
	if (target_cpu == CORE_ID_INVALID || target_cpu >= Taskman::PCU_CORES) return false;
	const stduint current_cpu = Taskman::getID();
	if (target_cpu == current_cpu) return false;
	auto percore = Taskman::PCU_CORES_PERCORE[target_cpu];
	if (!percore || percore->state != CoreState::Online) return false;
	// Taskman::SendWakeIPI(target_cpu);
	Taskman::SendRescheduleIPI(target_cpu);
	return true;
}

static stduint CountQueuedReadyTasks(stduint limit) {
	stduint count = 0;
	for (int idx = 0; idx < 32; ++idx) {
		ThreadBlock* node = Taskman::priority_queues[idx].head;
		stduint guard = 0;
		while (node) {
			if (node->state == ThreadBlock::State::Ready) {
				if (++count >= limit) return count;
			}
			node = node->queue_state_next;
			if (++guard > 4096) return count;
		}
		node = Taskman::expired_queues[idx].head;
		guard = 0;
		while (node) {
			if (node->state == ThreadBlock::State::Ready) {
				if (++count >= limit) return count;
			}
			node = node->queue_state_next;
			if (++guard > 4096) return count;
		}
	}
	return count;
}

bool WakeOneIdleApForReadyWork() {
	#if _SYS_MULTICORE
	if (!g_enable_ap_scheduling) return false;
	if (Taskman::PCU_CORES <= 1) return false;
	if (Taskman::getID() != 0) return false;

	SpinlockLocal guard(&scheduler_lock);
	// if (CountQueuedReadyTasks(2) < 2) return false;

	static stduint next_ap = 1;
	for0(try_i, Taskman::PCU_CORES - 1) {
		if (next_ap >= Taskman::PCU_CORES) {
			next_ap = 1;
		}
		auto percore = Taskman::PCU_CORES_PERCORE[next_ap];
		if (percore &&
			percore->state == CoreState::Online &&
			Taskman::current_thread(next_ap) == Taskman::idle_thread(next_ap)) {
			if (Taskman::switching_out_threads(next_ap) != nullptr &&
				Taskman::switching_out_threads(next_ap) != Taskman::idle_thread(next_ap)) {
				Taskman::switching_out_threads(next_ap)->just_schedule = 0;
				Taskman::switching_out_threads(next_ap) = nullptr;
			}
			if (Taskman::switching_out_threads(next_ap) == nullptr ||
				!Taskman::switching_out_threads(next_ap)->just_schedule) {
				Taskman::SendRescheduleIPI(next_ap);
				next_ap++;
				return true;
			}
		}
		next_ap++;
	}
	#endif
	return false;
}

extern SpinlockBlock<unsigned> cores_count;
extern "C" void AP_Main(stduint core_id) {
	Taskman::InitializeCurrentCoreId(core_id);
	auto percore = Taskman::PCU_CORES_PERCORE[core_id];
	if (!percore) {
		plogerro("[COREMAN] AP core%u missing PERCORE", core_id);
		loop HALT();
	}
	auto idle = Taskman::idle_thread(core_id);
	if (!idle) {
		plogerro("[COREMAN] AP core%u missing idle thread", core_id);
		loop HALT();
	}
	if (!InitializeLocalApicOnAp()) {
		plogerro("[COREMAN] AP core%u could not enter the BSP LAPIC mode", core_id);
		loop HALT();
	}
	idle->processor_id = core_id;
	idle->state = ThreadBlock::State::Running;
	Taskman::current_thread(core_id) = idle;
	BindCurrentKernelEntryStack(idle, core_id);
	#if CONFIG_ENABLE_MMU
	unsigned pat_a, pat_b, pat_c, pat_d;
	_IO_CPUID(1, 0, &pat_a, &pat_b, &pat_c, &pat_d);
	if ((pat_d & (1u << 16)) && !uni::EnablePagingPAT()) {
		plogerro("[PAGING] AP core%u failed to configure PAT", core_id);
		loop HALT();
	}
	if (pat_d & (1u << 16)) setCR3(getCR3());
	#endif
	loadIDT(mglb(0x800), 256 * sizeof(gate_t) - 1);
	IC[IRQ_TLB_SHOOTDOWN_IPI].setRange(mglb(Handint_TLB_SHOOTDOWN_Entry), SegCo32);
	IC[IRQ_RESCHED_IPI].setRange(mglb(Handint_RESCHED_Entry), SegCo32);
	IC[IRQ_WAKE_IPI].setRange(mglb(Handint_WAKE_Entry), SegCo32);
	if (percore->tss_selector) {
		loadTask(percore->tss_selector);
	}
	_ASM("LLDT %w0" : : "r"(SegGLDT) : "memory");
	#if CONFIG_DEBUG_CPUSUSAGE
	Sysinfo::RecordCpuCoreOnline(core_id, true);
	#endif
	percore->state = CoreState::Online;
	register_interrupt_handler(IRQ_TLB_SHOOTDOWN_IPI, HandleTLBShootdownIPI);
	register_interrupt_handler(IRQ_RESCHED_IPI, HandleRescheduleIPI);
	register_interrupt_handler(IRQ_WAKE_IPI, HandleWakeIPI);
	EnableSSE();
	IC.enInterrupt();
	//
	ploginfo("[COREMAN] AP core%u online, lapic=%[x], tss=%[x]", core_id, percore->lapic_id, percore->tss_selector);
	--*cores_count.Lock();
	loop Taskman::Halt();
}
#elif _MCCA == 0x8664
extern "C" void* higher_stacks[];
static void BindCurrentKernelEntryStack(ThreadBlock* th, stduint cpuid) {
	if (!th) return;
	auto percore = Taskman::PCU_CORES_PERCORE[cpuid];
	if (!percore) return;
	percore->current_thread = th;
	// Transition stack (jump board) used for ring3 entry and SYSRET
	percore->kernel_rsp = TRANSITION_STACK_TOP - cpuid * TRANSITION_STACK_SIZE;
	percore->tss.RSP0 = percore->kernel_rsp;
	
	// Real kernel stack for the thread
	if (th->stack_levladdr && th->stack_size) {
		percore->kernel_stack = _IMM(th->stack_levladdr) + th->stack_size - 0x10;
	} else {
		percore->kernel_stack = percore->kernel_rsp;
	}
	if (!percore->current_thread) {
		printlog(_LOG_FATAL, "x64 sched assert: null current_thread on CPU%u", cpuid);
	}
	if (!percore->kernel_rsp) {
		printlog(_LOG_FATAL, "x64 sched assert: zero kernel_rsp on CPU%u TID%u", cpuid, th->tid);
	}
	if (percore->tss.RSP0 != percore->kernel_rsp) {
		printlog(_LOG_FATAL,
			"x64 sched assert: TSS.RSP0 mismatch on CPU%u TID%u rsp0=%[x] krsp=%[x]",
			cpuid, th->tid, percore->tss.RSP0, percore->kernel_rsp);
	}
}
#endif

void Taskman::EnqueueReady(ThreadBlock* pb, bool lock) {
	stduint old_if = 0;
	if (lock) old_if = scheduler_lock.Acquire();
	if (pb->state != ThreadBlock::State::Ready && pb->state != ThreadBlock::State::Running) {
		if (lock) scheduler_lock.Release(old_if);
		return;
	}
	#if _MCCA == 0x8632
	RequireSchedulableKernelStackMetadata(pb, "EnqueueReady");
	#endif
	int idx = pb->priority + 16;
	if (idx < 0) idx = 0;
	if (idx > 31) idx = 31;

	if (pb->queue_state_next != nullptr || pb->queue_state_prev != nullptr || priority_queues[idx].head == pb) {
		if (lock) scheduler_lock.Release(old_if);
		return;// duplicate check
	}

	
	pb->queue_state_next = nullptr;
	if (priority_queues[idx].tail) {
		priority_queues[idx].tail->queue_state_next = pb;
		pb->queue_state_prev = priority_queues[idx].tail;
		priority_queues[idx].tail = pb;
	} else {
		priority_queues[idx].head = priority_queues[idx].tail = pb;
		pb->queue_state_prev = nullptr;
	}
	ready_bitmap |= (1U << idx);
	if (lock) scheduler_lock.Release(old_if);
}

void Taskman::EnqueueExpired(ThreadBlock* pb, bool lock) {
	stduint old_if = 0;
	if (lock) old_if = scheduler_lock.Acquire();
	if (pb->state != ThreadBlock::State::Ready && pb->state != ThreadBlock::State::Running) {
		if (lock) scheduler_lock.Release(old_if);
		return;
	}
	#if _MCCA == 0x8632
	RequireSchedulableKernelStackMetadata(pb, "EnqueueExpired");
	#endif
	int idx = pb->priority + 16;
	if (idx < 0) idx = 0;
	if (idx > 31) idx = 31;

	if (pb->queue_state_next != nullptr || pb->queue_state_prev != nullptr || expired_queues[idx].head == pb) {
		if (lock) scheduler_lock.Release(old_if);
		return; // duplicate check
	}
	
	pb->is_expired = true;
	
	pb->queue_state_next = nullptr;
	if (expired_queues[idx].tail) {
		expired_queues[idx].tail->queue_state_next = pb;
		pb->queue_state_prev = expired_queues[idx].tail;
		expired_queues[idx].tail = pb;
	} else {
		expired_queues[idx].head = expired_queues[idx].tail = pb;
		pb->queue_state_prev = nullptr;
	}
	expired_bitmap |= (1U << idx);
	if (lock) scheduler_lock.Release(old_if);
}

void Taskman::DequeueReady(ThreadBlock* pb, bool lock) {
	stduint old_if = 0;
	if (lock) old_if = scheduler_lock.Acquire();
	int idx = pb->priority + 16;
	if (idx < 0) idx = 0;
	if (idx > 31) idx = 31;

	bool in_active = false;
	bool in_expired = false;

	if (priority_queues[idx].head == pb) { 
		in_active = true; 
		priority_queues[idx].head = pb->queue_state_next; 
	} else if (expired_queues[idx].head == pb) { 
		in_expired = true; 
		expired_queues[idx].head = pb->queue_state_next; 
	} else {
		if (priority_queues[idx].tail == pb) in_active = true;
		else if (expired_queues[idx].tail == pb) in_expired = true;
	}

	if (pb->queue_state_prev) pb->queue_state_prev->queue_state_next = pb->queue_state_next;
	if (pb->queue_state_next) pb->queue_state_next->queue_state_prev = pb->queue_state_prev;

	if (in_active && priority_queues[idx].tail == pb) priority_queues[idx].tail = pb->queue_state_prev;
	if (in_expired && expired_queues[idx].tail == pb) expired_queues[idx].tail = pb->queue_state_prev;

	pb->queue_state_prev = pb->queue_state_next = nullptr;

	if (in_active && !priority_queues[idx].head) ready_bitmap &= ~(1U << idx);
	if (in_expired && !expired_queues[idx].head) expired_bitmap &= ~(1U << idx);
	if (lock) scheduler_lock.Release(old_if);
}

ThreadBlock* Taskman::PickNext() {
	// If the A-Type TS segment (bits 16-31) is empty in Ready, but populated in Expired, Swap!
	if ((ready_bitmap & 0xFFFF0000) == 0 && (expired_bitmap & 0xFFFF0000) != 0) {
		for (int i = 16; i < 32; i++) {
			priority_queues[i] = expired_queues[i];
			expired_queues[i].head = expired_queues[i].tail = nullptr;
			
			// Reset is_expired flag for all tasks in the new epoch
			ThreadBlock* node = priority_queues[i].head;
			while (node) {
				node->is_expired = false;
				node = node->queue_state_next;
			}
		}
		ready_bitmap |= (expired_bitmap & 0xFFFF0000);
		expired_bitmap &= 0x0000FFFF;
	}

	if (!ready_bitmap) return nullptr;
	const stduint current_cpuid = getID();
	uint32 original_bitmap = ready_bitmap;
	bool skipped_due_to_affinity = false;
	while (original_bitmap) {
		uint32 idx = __builtin_ctz(original_bitmap);
		ThreadBlock* node = priority_queues[idx].head;
		while (node) {
			if (!node->just_schedule && node->state != ThreadBlock::State::Running) {
				bool active_on_other_cpu = false;
				for0 (c, Taskman::PCU_CORES) {
					if (c != current_cpuid && current_thread(c) == node) {
						active_on_other_cpu = true;
						#if 0 && defined(_DEBUG)
						ploginfo("[SMP] PickNext: Th%u already running on CPU%u, attempted pick on CPU%u!", node->tid, (unsigned)c, (unsigned)current_cpuid);
						#endif
						break;
					}
				}
				if (!active_on_other_cpu) {
					bool runnable_here = true;
					#if _MCCA == 0x8632
					runnable_here = (node->ring_coreid == CORE_ID_INVALID || node->ring_coreid == current_cpuid);
					#endif
					if (runnable_here) {
						// Check whether node is in the array: 
						for0 (i, Taskman::PCU_CORES) {
							if (switching_out_threads(i) == node) {
								switching_out_threads(i) = nullptr;
								break;
							}
						}
						return node;
					} else {
						#if _MCCA == 0x8632
						skipped_due_to_affinity = true;
						#endif
					}
				}
			}
			node = node->queue_state_next;
		}
		original_bitmap &= ~(1U << idx);
	}

	#if _MCCA == 0x8632
	// Fallback: if this CPU is blocked only by affinity in the active epoch,
	// allow it to steal a runnable task from the A-Type expired queues.
	if (skipped_due_to_affinity && (expired_bitmap & 0xFFFF0000)) {
		uint32 temp_expired = expired_bitmap & 0xFFFF0000;
		while (temp_expired) {
			uint32 idx = __builtin_ctz(temp_expired);
			ThreadBlock* node = expired_queues[idx].head;
			while (node) {
				if (!node->just_schedule && node->state != ThreadBlock::State::Running) {
					bool active_on_other_cpu = false;
					for0 (c, Taskman::PCU_CORES) {
						if (c != current_cpuid && current_thread(c) == node) {
							active_on_other_cpu = true;
							#if 0 && defined(_DEBUG)
							ploginfo("[SMP] PickNext (expired): Th%u already running on CPU%u, attempted pick on CPU%u!", node->tid, (unsigned)c, (unsigned)current_cpuid);
							#endif
							break;
						}
					}
					if (!active_on_other_cpu) {
						bool runnable_here = (node->ring_coreid == CORE_ID_INVALID || node->ring_coreid == current_cpuid);
						if (runnable_here) {
							for0 (i, Taskman::PCU_CORES) {
								if (switching_out_threads(i) == node) {
									switching_out_threads(i) = nullptr;
									break;
								}
							}
							return node;
						}
					}
				}
				node = node->queue_state_next;
			}
			temp_expired &= ~(1U << idx);
		}
	}
	#endif
	return nullptr;
}

static void BlockThreadLocked(ThreadBlock* thread, ThreadBlock::BlockReason reason) {
	Taskman::DequeueReady(thread, false);
	if (thread->pending_wake & reason) {
		thread->pending_wake = ThreadBlock::BlockReason(thread->pending_wake & ~reason);
		thread->block_reason = ThreadBlock::BlockReason(thread->block_reason & ~reason);
		return;
	}
	thread->state = ThreadBlock::State::Pended;
	thread->block_reason = ThreadBlock::BlockReason(thread->block_reason | reason);
}

void ThreadBlock::Block(BlockReason reason) {
	SpinlockLocal guard(&scheduler_lock);
	BlockThreadLocked(this, reason);
}

static void UnblockThreadLocked(ThreadBlock* thread, ThreadBlock::BlockReason reason) {
	thread->block_reason = ThreadBlock::BlockReason(thread->block_reason & ~reason);
	if (thread->block_reason == ThreadBlock::BlockReason::BR_None) {
		if (thread->state == ThreadBlock::State::Running) {
			thread->pending_wake = ThreadBlock::BlockReason(thread->pending_wake | reason);
			return;
		}
		if (thread->state == ThreadBlock::State::Ready) return;
		thread->state = ThreadBlock::State::Ready;//{} else panic...
		if (thread->is_expired) {
			Taskman::EnqueueExpired(thread, false);
		} else {
			Taskman::EnqueueReady(thread, false);
		}
		#if _MCCA == 0x8632
		WakeThreadOnRecordedCpu(thread);
		#endif
	}
}

void ThreadBlock::Unblock(BlockReason reason) {
	SpinlockLocal guard(&scheduler_lock);
	UnblockThreadLocked(this, reason);
}

bool Taskman::UnblockThread(stduint tid, ThreadBlock::BlockReason reason) {
	SpinlockLocal guard(&scheduler_lock);
	// Resolve the TID while holding the scheduler lock so deferred wakeups cannot use a freed thread.
	for (auto* node = thchain.Root(); node; node = node->next) {
		auto* thread = cast<ThreadBlock*>(node->offs);
		if (thread->tid != tid) continue;
		if (thread->state == ThreadBlock::State::Exited ||
			thread->state == ThreadBlock::State::Invalid) return false;
		if (!(_IMM(thread->block_reason) & _IMM(reason))) return false;
		UnblockThreadLocked(thread, reason);
		return true;
	}
	return false;
}

#if (_MCCA & 0xFF00) == 0x8600
namespace {
	Devs::StorageWaiter* active_storage_waiters = nullptr;
	stduint storage_wait_generation = 0;

	void WakeStorageWaiterLocked(Devs::StorageWaiter& waiter) {
		auto* thread = waiter.thread;
		if (thread->state != ThreadBlock::State::Pended) return;
		// Repeated IRQs must not leave pending_wake set for an unrelated future REST.
		if (thread->block_reason & ThreadBlock::BlockReason::BR_Resting)
			UnblockThreadLocked(thread, ThreadBlock::BlockReason::BR_Resting);
	}
}

bool Taskman::PrepareStorageWait(Devs::StorageWaitContext& wait, Devs::StorageWaiter& waiter,
	ThreadBlock* thread, uint32 observed) {
	SpinlockLocal guard(&scheduler_lock);
	if (!thread || wait.notification.load(uni::MemoryOrder_Acquire) != observed) return false;
	for (auto* active = active_storage_waiters; active; active = active->next_active)
		if (active->thread == thread) return false;
	BlockThreadLocked(thread, ThreadBlock::BlockReason::BR_Resting);
	if (!(thread->block_reason & ThreadBlock::BlockReason::BR_Resting)) return false;
	if (!++storage_wait_generation) ++storage_wait_generation;
	waiter = {&wait, thread, wait.waiters, active_storage_waiters, storage_wait_generation};
	wait.waiters = &waiter;
	active_storage_waiters = &waiter;
	return true;
}

void Taskman::CancelStorageWait(stduint tid, bool lock) {
	bool old_if = false;
	if (lock) old_if = scheduler_lock.Acquire();
	for (auto** active = &active_storage_waiters; *active; active = &(*active)->next_active) {
		auto* waiter = *active;
		if (waiter->thread->tid != tid) continue;
		for (auto** link = &waiter->context->waiters; *link; link = &(*link)->next) {
			if (*link != waiter) continue;
			*link = waiter->next;
			break;
		}
		*active = waiter->next_active;
		break;
	}
	if (lock) scheduler_lock.Release(old_if);
}

void Taskman::NotifyStorageWait(Devs::StorageWaitContext& wait, stduint tid) {
	SpinlockLocal guard(&scheduler_lock);
	wait.notification.fetch_add(1, uni::MemoryOrder_Release);
	for (auto* waiter = wait.waiters; waiter; waiter = waiter->next) {
		if (tid == ~stduint(0) || waiter->thread->tid == tid) WakeStorageWaiterLocked(*waiter);
	}
}

void Taskman::WakeStorageWait(stduint generation) {
	SpinlockLocal guard(&scheduler_lock);
	// Cancellation unlinks under this same lock before the caller can reuse its stack node.
	for (auto* waiter = active_storage_waiters; waiter; waiter = waiter->next_active) {
		if (waiter->generation != generation) continue;
		WakeStorageWaiterLocked(*waiter);
		return;
	}
}
#endif

static uni::Atomic<stduint> next_global_id = 1;

bool Taskman::Append(ProcessBlock* task) {
	SpinlockLocal guard(&scheduler_lock);
	task->pid = next_global_id.fetch_add(1, uni::MemoryOrder_Seq_Cst);

	// Hierarchical Process Tree: Link to parent
	ProcessBlock* pparent = nullptr;
	for (auto nod = chain.Root(); nod; nod = nod->next) {
		auto task_node = cast<ProcessBlock*>(nod->offs);
		if (task_node->pid == task->parent_id) {
			pparent = task_node;
			break;
		}
	}

	if (pparent) {
		task->sibling_next = pparent->child_list_head;
		pparent->child_list_head = task;
	}

	Dnode* insert_after = chain.Last();
	// Dnode* insert_after = nullptr;
	// for (auto nod = chain.Root(); nod; nod = nod->next) {
	// 	if (cast<ProcessBlock*>(nod->offs)->pid > task->pid) break;
	// 	insert_after = nod;
	// }

	chain.Append(task, false, insert_after);
	task->state = ProcessBlock::State::Active;

	if (0 && task->pid >= 8) {
		ploginfo("--- Audit of all Threads (New PID %u) ---", task->pid);
		for (auto nod = thchain.Root(); nod; nod = nod->next) {
			auto th = cast<ThreadBlock*>(nod->offs);
			ploginfo("TID %u: StackPhys=%[x], PB=%[x]", th->tid, th->stack_levladdr, th->parent_process);
		}
		ploginfo("------------------------------------------");
	}
	return true;
}

bool Taskman::AppendThread(ThreadBlock* task) {
	SpinlockLocal guard(&scheduler_lock);
	if (task->parent_process && task->parent_process->main_thread == task) {
		task->tid = task->parent_process->pid;
	}
	else {
		task->tid = next_global_id.fetch_add(1, uni::MemoryOrder_Seq_Cst);
	}

	Dnode* insert_after = thchain.Last();
	// Dnode* insert_after = nullptr;
	// for (auto nod = thchain.Root(); nod; nod = nod->next) {
	// 	if (cast<ThreadBlock*>(nod->offs)->tid > task->tid) break;
	// 	insert_after = nod;
	// }
	#if _MCCA == 0x8632
	RequireSchedulableKernelStackMetadata(task, "AppendThread");
	#endif
	thchain.Append(task, false, insert_after);
	
	task->state = ThreadBlock::State::Ready;
	EnqueueReady(task, false);
	return true;
}

ProcessBlock* Taskman::Locate(stduint taskid) {
	SpinlockLocal guard(&scheduler_lock);
	for (auto nod = chain.Root(); nod; nod = nod->next) {
		auto task = cast<ProcessBlock*>(nod->offs);
		if (task->pid == taskid) return task;
	}
	return nullptr;
}

ThreadBlock* Taskman::LocateThread(stduint tid) {
	SpinlockLocal guard(&scheduler_lock);
	for (auto nod = thchain.Root(); nod; nod = nod->next) {
		auto th = cast<ThreadBlock*>(nod->offs);
		if (th->tid == tid) return th;
	}
	return nullptr;
}

// Called by kernel timer registration; retain state before releasing scheduler_lock.
uni::SharedPtr<ThreadTimerState> Taskman::AcquireThreadTimerState(stduint tid) {
	SpinlockLocal guard(&scheduler_lock);
	for (auto* node = thchain.Root(); node; node = node->next) {
		auto* th = cast<ThreadBlock*>(node->offs);
		if (th->tid != tid) continue;
		if (!th->parent_process || th->parent_process->state != ProcessBlock::State::Active) return {};
		if (th->state != ThreadBlock::State::Running && th->state != ThreadBlock::State::Ready && th->state != ThreadBlock::State::Pended) return {};
		if (_IMM(th->block_reason) & _IMM(ThreadBlock::BlockReason::BR_Exiting)) return {};
		if (!th->timer_state || th->timer_state->closed.load(uni::MemoryOrder_Acquire)) return {};
		return th->timer_state;
	}
	return {};
}

static auto
ifContinueProcess(ThreadBlock* old_pb) -> bool {
	using TBS = ThreadBlock::State;
	// Timeslice management (A-Type context)
	if (old_pb->state == TBS::Running) {
		if (old_pb->priority >= 0) {
			if (old_pb->time_slice > 0) {
				old_pb->time_slice--;
				return true; // Continue same task
			} else {
				Taskman::DequeueReady(old_pb, false);
				old_pb->state = TBS::Ready;
				
				// Enqueue to Expired Queue for Epoch A-Type Scheduling
				Taskman::EnqueueExpired(old_pb, false); 
				
				// Allocation mapping:
				old_pb->time_slice = 3 - (old_pb->priority >> 2);
			}
		} else {
			// RT management (B-Type)
			if (old_pb->time_slice > 0) {
				old_pb->time_slice--;
				return true; // Continue same task
			} else {
				Taskman::DequeueReady(old_pb, false);
				old_pb->state = TBS::Ready;
				Taskman::EnqueueReady(old_pb, false); // Re-queue at tail (Round-Robin for same RT priority)
				old_pb->time_slice = 4; // RT tasks also get 4 slices to avoid hogging forever if yielding is missed
			}
		}
	} else if (old_pb && old_pb->state != TBS::Ready && old_pb->state != TBS::Uninit) {
		// e.g. Pended or Hanging, already handled by DequeueReady elsewhere or below
	} else if (old_pb && old_pb->state == TBS::Ready) {
		// Nothing special, already in queue
	}
	return false;
}

static void SettleSwitchingOutThread(stduint cpuid) {
	if (Taskman::switching_out_threads(cpuid) != nullptr) {
		auto completed_th = Taskman::switching_out_threads(cpuid);
		#if defined(_ARCH_ARM_ProfileM)
		if (cortexm_switch_control.phase != CortexMSwitchPhase::Idle ||
			completed_th->just_schedule) return;
		Taskman::switching_out_threads(cpuid) = nullptr;
		if (completed_th->state == ThreadBlock::State::Hanging && completed_th->is_detached) {
			completed_th->cortexm_retire_next = cortexm_retired_threads;
			cortexm_retired_threads = completed_th;
		}
		#else
		if (completed_th->state == ThreadBlock::State::Hanging && completed_th->is_detached) {
			Taskman::DestroyThread(completed_th);
		}
		completed_th->just_schedule = 0;
		Taskman::switching_out_threads(cpuid) = nullptr;
		#endif
	}
}

#if defined(_ARCH_ARM_ProfileM)
void Taskman::ReapRetiredCortexMThreads() {
	if (!CortexMInThreadMode()) return;
	while (true) {
		ThreadBlock* retired = nullptr;
		bool old_if = scheduler_lock.Acquire();
		if (cortexm_switch_control.phase == CortexMSwitchPhase::Idle) {
			SettleSwitchingOutThread(getID());
			retired = cortexm_retired_threads;
			if (retired) {
				cortexm_retired_threads = retired->cortexm_retire_next;
				retired->cortexm_retire_next = nullptr;
			}
		}
		scheduler_lock.Release(old_if);
		if (!retired) return;
		DestroyThread(retired);
	}
}
#endif


/**
 * Mecocoa O(1) Priority Scheduler
 * 
 * B-Type (Real-Time): priority -16 ~ -1
 *  - Enqueued strictly to the `priority_queues` (Active Queue).
 *  - When time-slice expires, it is re-enqueued to the Active Queue tail.
 *  - High priority tasks will infinitely starve lower priority tasks as long as they demand CPU.
 * 
 * A-Type (Time-Slice): priority 0 ~ 15
 *  - Implements an Epoch-based Active/Expired Queue Mechanism.
 *  - Enqueued initially to the `priority_queues` (Active Queue).
 *  - When time-slice expires, it is enqueued to the `expired_queues` (Expired Queue).
 *  - Expired tasks CANNOT be scheduled until the entire Active Queue for A-Type tasks is empty.
 *  - Once empty, PickNext() triggers an Epoch Swap (Active <-> Expired), restoring all A-Type tasks.
 *  - This guarantees macro-level CPU share without starvation while maintaining strict micro-level preemption.
 */

 // before calling, the task may be pended
#if 1
extern "C" void* ring3_iret_stacks[PCU_CORES_MAX];
auto Taskman::Schedule(bool omit_slice)->decltype(Schedule())
{
	#if defined(_ARCH_ARM_ProfileM)
	if (CortexMInThreadMode()) ReapRetiredCortexMThreads();
	#endif
	bool old_if = scheduler_lock.Acquire();
	using TBS = ThreadBlock::State;
	stduint cpuid = getID();
	#if defined(_ARCH_ARM_ProfileM)
	if (cortexm_switch_control.phase != CortexMSwitchPhase::Idle) {
		cortexm_switch_control.deferred_schedule = 1;
		scheduler_lock.Release(old_if);
		return;
	}
	#endif

	// Release the CPU's hold on switching output thread in clock cycle.
	SettleSwitchingOutThread(cpuid);

	auto old_tb = current_thread(cpuid);
	if (!old_tb) {
		plogerro("Taskman:Schedule: No current task found for CPU %d", cpuid);
		HALT();
		return;
	}
	#if CONFIG_DEBUG_STACKSIZE
	old_tb->ObserveStackPointer(_IMM(&cpuid), false);
	if (old_tb->stack_lineaddr != old_tb->stack_levladdr) {
		old_tb->ObserveStackPointer(_IMM(&cpuid), true);
		old_tb->ObserveStackPointer(old_tb->context.SP, true);
	}
	#endif
	#if defined(_ARCH_ARM_ProfileM)
	if (_in_svc_handler()) { scheduler_lock.Release(old_if); return; }// a tick inside a syscall must not re-map or switch; abort before touching any state
	if (cortexm_switch_control.deferred_schedule) {
		cortexm_switch_control.deferred_schedule = 0;
		omit_slice = true;
	}
	#endif
	bool is_idle = (old_tb == idle_thread(cpuid));
	if (!omit_slice) {
		if (!is_idle && ifContinueProcess(old_tb)) {
			scheduler_lock.Release(old_if);
			return;
		}
		else if (is_idle) {
			if (!ready_bitmap && !expired_bitmap) {
				scheduler_lock.Release(old_if);
				return;// continue idle
			}
		}
	}
	else {
		auto s = old_tb->state;
		if (s == TBS::Pended || s == TBS::Hanging || s == TBS::Invalid) {
			// Already handled by Block(); don't touch state or queues
		}
		else if (!is_idle) {
			Taskman::DequeueReady(old_tb, false);
			old_tb->state = TBS::Ready;
			if (s == TBS::Running || s == TBS::Ready) Taskman::EnqueueExpired(old_tb, false);
		}
		else {
			old_tb->state = TBS::Ready;
		}
	}
	auto new_tb = PickNext();
	if (!new_tb) {
		// Fallback to self if runnable, otherwise switch to Idle thread
		if (old_tb->state == TBS::Running || old_tb->state == TBS::Ready) {
			new_tb = old_tb;
		}
		else {
			new_tb = idle_thread(cpuid);
			// Just in case idle_thread isn't set up yet, spin locally
			if (!new_tb) {
				scheduler_lock.Release(old_if);
				do {
					IC.enInterrupt();
					Taskman::Halt();
					IC.enInterrupt(false);
				} while (!(new_tb = PickNext()));
				old_if = scheduler_lock.Acquire();
			}
		}
	}
	if (new_tb == old_tb) {
		if (old_tb->state == TBS::Ready) old_tb->state = TBS::Running;
		Taskman::DequeueReady(old_tb, false);
		old_tb->processor_id = cpuid;
		scheduler_lock.Release(old_if);
		return;
	}

	if (new_tb != idle_thread(cpuid)) {
		Taskman::DequeueReady(new_tb, false);
	}

	if (new_tb->state == TBS::Uninit) new_tb->state = TBS::Ready;
	if (old_tb->state == TBS::Running && new_tb->state == TBS::Ready) {
		old_tb->state = TBS::Ready;
		new_tb->state = TBS::Running;
	}
	else if (new_tb->state == TBS::Ready) {
		new_tb->state = TBS::Running;
	}
	else {
		printlog(_LOG_FATAL, "task switch error state (TID%u, State%u)", new_tb->tid, _IMM(new_tb->state));
	}

	new_tb->processor_id = cpuid;
	#if !defined(_ARCH_ARM_ProfileM)
	#if CONFIG_DEBUG_CPUSUSAGE
	const auto cpu_interrupt = Sysinfo::SuspendCpuInterrupts(cpuid);
	#endif
	current_thread(cpuid) = new_tb;
	#if CONFIG_DEBUG_CPUSUSAGE
	Sysinfo::RecordCpuSwitch(cpuid, new_tb == idle_thread(cpuid));
	#endif
	#if (_MCCA & 0xFF00) == 0x8600
	BindCurrentKernelEntryStack(new_tb, cpuid);
	#endif
	#endif

	// [DIAG] Check stack canary for old_tb
	#if (_MCCA & 0xFF00) == 0x8600 && defined(_DEBUG)
	if (old_tb->stack_levladdr) {
		uint32* p = (uint32*)old_tb->stack_levladdr;
		uint32 canary = *(uint32*)old_tb->stack_levladdr;
		if (canary != 0xDEADBEEF) {
			plogerro("[STACK] TID%x canary=%x [%x] %p", old_tb->tid, canary, p[0], p);
		}
	}
	#if _MCCA == 0x8632
	if (treat<uint32>(ring3_iret_stacks[cpuid]) != 0xdeadbeef) {
		plogerro("[STACK] TID%x iret stack canary=%x", old_tb->tid, treat<uint32>(ring3_iret_stacks[cpuid]));
	}
	#endif
	#endif

	old_tb->just_schedule = 1;
	switching_out_threads(cpuid) = old_tb;
	#if defined(_ARCH_ARM_ProfileM)
	cortexm_switch_control.outgoing = old_tb;
	cortexm_switch_control.incoming = new_tb;
	cortexm_switch_control.cpu_id = cpuid;
	CortexMSwitchBarrier();
	cortexm_switch_control.phase = CortexMSwitchPhase::Pending;
	CortexMSwitchBarrier();
	#endif

	#if _MCCA == 0x8632 || _MCCA == 0x8664 || defined(_ARCH_ARM_ProfileM) || (defined(_ARCH_ARM_ProfileA) && __BITS__ == 32)
	ReleaseSchedulerLockForSwitch();
	#else
	scheduler_lock.Release(old_if);
	#endif
	if (0 && cpuid) {
		ploginfo("[CPU%u]SCH: Th%u -> Th%u", cpuid, old_tb->tid, new_tb->tid);
	}
	#if defined(_ARCH_ARM_ProfileM)
	((void(*)(NormalTaskContext*, NormalTaskContext*, bool))SwitchTaskContext)(
		&new_tb->context, &old_tb->context, old_if);
	if (CortexMInThreadMode()) ReapRetiredCortexMThreads();
	#elif defined(_ARCH_ARM_ProfileA) && __BITS__ == 32
	((void(*)(NormalTaskContext*, NormalTaskContext*, bool))SwitchTaskContext)(
		&new_tb->context, &old_tb->context, old_if);
	#elif _MCCA == 0x8664
	if (_IMM(&new_tb->context) & 0xF) plogerro("Sch1(%p)", &new_tb->context);
	((void(*)(NormalTaskContext*, NormalTaskContext*, bool))mglb(SwitchTaskContext))(&new_tb->context, &old_tb->context, old_if);
	#elif _MCCA == 0x8632
	if (_IMM(&new_tb->context) & 0xF) plogerro("Sch1(%p)", &new_tb->context);
	((void(*)(NormalTaskContext*, NormalTaskContext*))mglb(SwitchTaskContext))(&new_tb->context, &old_tb->context);
	#else
	SwitchTaskContext(&new_tb->context, &old_tb->context);
	#endif
	#if CONFIG_DEBUG_CPUSUSAGE && !defined(_ARCH_ARM_ProfileM)
	Sysinfo::ResumeCpuInterrupts(cpu_interrupt);
	#endif
}
#else
auto Taskman::Schedule(bool omit_slice)->decltype(Schedule()) { }
#endif
void Taskman::SleepAndRelease(Spinlock* lk) {
	stduint cpuid = getID();
	auto old_tb = current_thread(cpuid);
	bool old_if = scheduler_lock.Acquire();
	#if CONFIG_DEBUG_STACKSIZE
	if (old_tb) {
		old_tb->ObserveStackPointer(_IMM(&cpuid), false);
		if (old_tb->stack_lineaddr != old_tb->stack_levladdr) {
			old_tb->ObserveStackPointer(_IMM(&cpuid), true);
			old_tb->ObserveStackPointer(old_tb->context.SP, true);
		}
	}
	#endif
	SettleSwitchingOutThread(cpuid);
	DequeueReady(old_tb, false);
	lk->Release(false);

	auto new_tb = PickNext();
	if (!new_tb) {
		new_tb = idle_thread(cpuid);
		if (!new_tb) {// idle is not ready
			scheduler_lock.Release(old_if);
			do {
				IC.enInterrupt();
				Taskman::Halt();
				IC.enInterrupt(false);
			} while (!(new_tb = PickNext()));
			old_if = scheduler_lock.Acquire();
		}
	}

	new_tb->processor_id = cpuid;
	#if !defined(_ARCH_ARM_ProfileM)
	#if CONFIG_DEBUG_CPUSUSAGE
	const auto cpu_interrupt = Sysinfo::SuspendCpuInterrupts(cpuid);
	#endif
	current_thread(cpuid) = new_tb;
	#if CONFIG_DEBUG_CPUSUSAGE
	Sysinfo::RecordCpuSwitch(cpuid, new_tb == idle_thread(cpuid));
	#endif
	#if (_MCCA & 0xFF00) == 0x8600
	BindCurrentKernelEntryStack(new_tb, cpuid);
	#endif
	#endif
	if (new_tb != idle_thread(cpuid)) {
		DequeueReady(new_tb, false);
	}
	new_tb->state = ThreadBlock::State::Running;

	old_tb->just_schedule = 1;
	switching_out_threads(cpuid) = old_tb;
	#if defined(_ARCH_ARM_ProfileM)
	cortexm_switch_control.outgoing = old_tb;
	cortexm_switch_control.incoming = new_tb;
	cortexm_switch_control.cpu_id = cpuid;
	CortexMSwitchBarrier();
	cortexm_switch_control.phase = CortexMSwitchPhase::Pending;
	CortexMSwitchBarrier();
	#endif

	#if _MCCA == 0x8632 || _MCCA == 0x8664 || defined(_ARCH_ARM_ProfileM) || (defined(_ARCH_ARM_ProfileA) && __BITS__ == 32)
	ReleaseSchedulerLockForSwitch();
	#else
	scheduler_lock.Release(old_if);
	#endif
	// No explicit unlock of scheduler_lock here, because earlier we unlock lk, but wait!
	#if defined(_ARCH_ARM_ProfileM)
	((void(*)(NormalTaskContext*, NormalTaskContext*, bool))SwitchTaskContext)(
		&new_tb->context, &old_tb->context, old_if);
	if (CortexMInThreadMode()) ReapRetiredCortexMThreads();
	#elif defined(_ARCH_ARM_ProfileA) && __BITS__ == 32
	((void(*)(NormalTaskContext*, NormalTaskContext*, bool))SwitchTaskContext)(
		&new_tb->context, &old_tb->context, old_if);
	#elif _MCCA == 0x8664
	if (_IMM(&new_tb->context) & 0xF) plogerro("Sch2(%p)", &new_tb->context);
	((void(*)(NormalTaskContext*, NormalTaskContext*, bool))mglb(SwitchTaskContext))(&new_tb->context, &old_tb->context, old_if);
	#elif _MCCA == 0x8632
	if (_IMM(&new_tb->context) & 0xF) plogerro("Sch2(%p)", &new_tb->context);
	((void(*)(NormalTaskContext*, NormalTaskContext*))mglb(SwitchTaskContext))(&new_tb->context, &old_tb->context);
	#else
	SwitchTaskContext(&new_tb->context, &old_tb->context);
	#endif
	#if CONFIG_DEBUG_CPUSUSAGE && !defined(_ARCH_ARM_ProfileM)
	Sysinfo::ResumeCpuInterrupts(cpu_interrupt);
	#endif
}
