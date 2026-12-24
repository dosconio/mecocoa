
#ifndef TASKMAN_HPP_
#define TASKMAN_HPP_

#include <c/task.h>
#include <cpp/lock>
#include <c/driver/mouse.h>
#include <c/system/paging.h>
#include <cpp/trait/BlockTrait.hpp>
#include <cpp/queue>
#include <cpp/vector>
#include <cpp/atomic>

#include "fileman.hpp"
#include "syscall.hpp"
#include "userman.hpp"
#include "taskman.com.hpp"
#include <c/API-POSIX/sys/mman.h>
#include <c/ISO_IEC_STD/signal.h>
#include <cpp/ISO_IEC_STD/memory>

#if defined(_ARCH_ARM_ProfileM)
#include "../archits/arm32/cortex-m/arch-schedul.hpp"
#endif

namespace uni { struct PipeChannel; }
namespace Devs { struct StorageWaitContext; struct StorageWaiter; }

struct MccaRectangle {
	stduint x = 0, y = 0, w = 0, h = 0;
	auto toRectangle() -> uni::Rectangle { return Rectangle(Point2(x, y), Size2(w, h)); }
};
struct SysMessage {
	enum Type {
		RUPT_TIMER,
		RUPT_MOUSE,
		RUPT_KBD,
		RUPT_FLUSH,
		RUPT_NEW_TERM,
		RUPT_SET_RES,
		RUPT_TTY_OUT,// async TTY text ready to render (sent by DevFs::writfl)
	} type = Type::RUPT_TIMER;
	union {
		MouseGeneralMessage mou_event;
		keyboard_event_t kbd_event;
		MccaRectangle rect;// RUPT_FLUSH
		Dnode* tty_node;// RUPT_TTY_OUT: which vtty has pending output
		struct { uint32 width, height; } res; // RUPT_SET_RES
	} args = {};
};
extern SpinlockBlock<uni::Queue<SysMessage>> message_queue_conv;// for serv_graf_loop

// >= 1
#ifndef PCU_CORES_MAX
#ifdef  CONFIG_MaxLocalLogicCore
#define PCU_CORES_MAX CONFIG_MaxLocalLogicCore
#else
#define PCU_CORES_MAX 16
#endif
#endif

static constexpr uint32 CORE_ID_INVALID = 0xFFFFFFFFu;
static constexpr stduint LAPIC_ID_MAP_SIZE = 256;
#if (_MCCA & 0xFF00) == 0x8600
extern stduint acpi_madt_addr;
extern stduint acpi_cpu_count;
extern uint32 acpi_cpu_lapic_ids[PCU_CORES_MAX];
uint32 GetCurrentLapicId();
#endif
#if _MCCA == 0x8632
static constexpr uint8 IRQ_TLB_SHOOTDOWN_IPI = 0xF0;
static constexpr uint8 IRQ_RESCHED_IPI = 0xF1;
static constexpr uint8 IRQ_WAKE_IPI = 0xF2;
#ifdef __cplusplus
extern "C" {
#endif
extern uint32 ap_lapicid_to_coreid[LAPIC_ID_MAP_SIZE];
extern stduint ap_higher_stack_tops[PCU_CORES_MAX];
extern stduint ap_ring3_iret_stack_tops[PCU_CORES_MAX];
extern volatile uint32 ap_resched_ipi_hits[PCU_CORES_MAX];
extern volatile uint32 ap_ring3_iret_guard_hits;
extern volatile uint32 ap_ring3_iret_last_lapicid;
extern volatile uint32 ap_ring3_iret_last_coreid;
#ifdef __cplusplus
}
#endif
void SendWakeAllApsIPI();
bool WakeOneIdleApForReadyWork();
#endif

#if _GUI_ENABLE
#define HIGHER_STACK_SIZE 0x10000 // 0xC000
#else
#define HIGHER_STACK_SIZE 0x8000
#endif

#if (_MCCA & 0xFF00) == 0x8600
enum {
	RING_M = 0,
	RING_S = 1,
	RING_U = 3,
};
#elif (_MCCA & 0xFF00) == 0x1000// RISCV
enum {
	RING_M = 3,
	RING_S = 1,
	RING_U = 0,
};
#elif (_MCCA & 0xFF00) == 0x2000// ARM
enum {
	RING_M = 0b11111,
	RING_S = 0b10011,
	RING_U = 0b10000,
};
#endif


#if (_MCCA & 0xFF00) == 0x8600
#define PERCORE_VBASE   0xFFFFFFFFB0000000ull
#define PERCORE_STRIDE  0x1000  // 4KB per CPU
static constexpr stduint TRANSITION_STACK_SIZE = 0x1000;
#if _MCCA == 0x8664
#define _NORMAL_RINGSTACK 0xFFFFFFFFC0001000ull
static constexpr stduint TRANSITION_STACK_BASE = 0xFFFFFFFFFFFFF000ull;
#elif _MCCA == 0x8632
#define _NORMAL_RINGSTACK 0xFFC01000ull
static constexpr stduint TRANSITION_STACK_BASE = 0xFFFFF000u;
#endif
static constexpr stduint TRANSITION_STACK_TOP = TRANSITION_STACK_BASE + (TRANSITION_STACK_SIZE - 0x10);

inline stduint GetCoreRingStackBase(stduint cpuid) {
	return _NORMAL_RINGSTACK + cpuid * 0x10000ull;
}

#if _MCCA == 0x8632
static inline stduint GetCoreTransitionStackBase(stduint cpuid) {
	return TRANSITION_STACK_BASE - cpuid * TRANSITION_STACK_SIZE;
}

static inline stduint GetCoreTransitionStackTop(stduint cpuid) {
	return TRANSITION_STACK_TOP - cpuid * TRANSITION_STACK_SIZE;
}
#endif


struct ThreadBlock;

enum class CoreState : uint32 {
	Empty = 0,
	Prepared = 1,
	Booting = 2,
	Online = 3,
	Failed = 4,
};

struct PERCORE {
	TSS_t tss; // offset 0x000: for hardware stack switching
	uint8 _pad0[128 - sizeof(TSS_t) % 128
		? 128 - sizeof(TSS_t) % 128 : 0];
#if _MCCA == 0x8664
	uint64 kernel_rsp;
	uint64 scratch;
	uint64 user_cr3;
	uint8 _pad1[128 - 24];
#endif
	ThreadBlock* current_thread;
	ThreadBlock* idle_thread;
	ThreadBlock* volatile switching_out_thread;
	uint8 _pad2[128 - 3 * sizeof(void*)];
	uint32 lapic_id;
	CoreState volatile state;
	stduint kernel_stack;
	#if _MCCA == 0x8632
	stduint tss_selector;
	stduint user_cr3;
	#endif
};
static_assert(sizeof(PERCORE) <= 0x1000, "PERCORE must fit in one 4KB page");
#if _MCCA == 0x8664
static_assert(offsetof(PERCORE, kernel_rsp) == 128, "PERCORE.kernel_rsp offset mismatch!");
static_assert(offsetof(PERCORE, scratch) == 136, "PERCORE.scratch offset mismatch!");
static_assert(offsetof(PERCORE, user_cr3) == 144, "PERCORE.user_cr3 offset mismatch!");
static_assert(offsetof(PERCORE, kernel_stack) == 392, "PERCORE.kernel_stack offset mismatch!");
#elif _MCCA == 0x8632
static_assert(LAPIC_ID_MAP_SIZE == 256, "AP trampoline direct map size mismatch!");
static_assert(offsetof(PERCORE, lapic_id) == 256, "PERCORE.lapic_id offset mismatch in AP trampoline!");
static_assert(offsetof(PERCORE, kernel_stack) == 264, "PERCORE.kernel_stack offset mismatch in x86_32!");
static_assert(offsetof(PERCORE, tss_selector) == 268, "PERCORE.tss_selector offset mismatch in x86_32!");
static_assert(offsetof(PERCORE, user_cr3) == 272, "PERCORE.user_cr3 offset mismatch in x86_32!");
#endif
extern uint32 g_lapicid_to_coreid[LAPIC_ID_MAP_SIZE];
// Published after the core records and both direct maps are complete; zero means BSP-only initialization.
extern "C" uni::Atomic<uint32> g_core_id_map_count;

#elif defined(_ARCH_ARM_ProfileA) && __BITS__ == 32
struct ThreadBlock;
struct PERCORE {
	ThreadBlock* current_thread;
	ThreadBlock* idle_thread;
	ThreadBlock* volatile switching_out_thread;
	byte* svc_stack;
	stduint svc_stack_size;
};
#else
struct PERCORE;
struct ThreadBlock;
extern ThreadBlock* PCU_CORES_current_thread[PCU_CORES_MAX];
extern ThreadBlock* PCU_CORES_idle_thread[PCU_CORES_MAX];
extern ThreadBlock* volatile PCU_CORES_switching_out_threads[PCU_CORES_MAX];
#endif

struct AsyncCommMsg {
	CommMsg msg = {};
};

// Process
#ifndef _ACCM
class ThreadBlock;
class FileDescriptor;
class CallgateFrame;
namespace uni { namespace Network { struct SocketAddress; } }

using Mutex = Mutex_T<ThreadBlock>;
using MutexLocal = MutexLocal_T<ThreadBlock>;
template <typename T>
using MutexBlock = MutexBlock_T<ThreadBlock, T>;
using Semaphore = Semaphore_T<ThreadBlock>;
using SemaphoreLocal = SemaphoreLocal_T<ThreadBlock>;


enum class VirtualMemoryAreaType {
	Anonymous = 0,
	File = 1,
	Device = 2,
};
enum class VirtualMemoryAreaMode {
	Private = 0,
	Shared = 1,
};
enum class VirtualMemoryAccess {
	Read = 0,
	Write,
	Execute,
};
#ifndef _ACCM
struct ProcSignals {
	struct _POSIX_sigaction sig_actions[_NSIG];
	_POSIX_sigset_t shared_pending_signals;

	ProcSignals() {
		for (int i = 0; i < _NSIG; i++) {
			sig_actions[i].sa_handler = SIG_DFL;
			_sigset_raw(&sig_actions[i].sa_mask) = 0;
			sig_actions[i].sa_flags = 0;
			sig_actions[i].sa_restorer = nullptr;
		}
		_sigset_raw(&shared_pending_signals) = 0;
	}
};
#endif
enum class VmaFaultCause {
	None,
	FileEnd,
};

struct VirtualMemoryArea {
	stduint vm_start;	// Align by 4KB page size
	stduint vm_end;		// Align by 4KB page size
	stduint vm_flags;	// Attributes (e.g. PGPROP_writable, PGPROP_user_access)
	stduint vm_prot = PROT_NONE; // Logical access is independent of hardware NX support.
	stduint vm_max_prot = PROT_READ | PROT_WRITE | PROT_EXEC; // Mapping-time grant survives protection changes and fork.
	bool vm_reservation = false; // Only a reserved span may be replaced by user MAP_FIXED.
	
	// File backing extensions
	VirtualMemoryAreaType vm_type = VirtualMemoryAreaType::Anonymous;
	VirtualMemoryAreaMode vm_mode = VirtualMemoryAreaMode::Private;
	uni::vfs_file* vfile = nullptr;
	uint64 file_offset = 0;

	VirtualMemoryArea() : vm_start(0), vm_end(0), vm_flags(0), vm_type(VirtualMemoryAreaType::Anonymous), vm_mode(VirtualMemoryAreaMode::Private), vfile(nullptr), file_offset(0) {}
	VirtualMemoryArea(stduint start, stduint end, stduint flags)
		: vm_start(start), vm_end(end), vm_flags(flags), vm_type(VirtualMemoryAreaType::Anonymous), vm_mode(VirtualMemoryAreaMode::Private), vfile(nullptr), file_offset(0) {
		if (flags & PGPROP_present) {
			vm_prot = PROT_READ;
			if (flags & PGPROP_writable) vm_prot |= PROT_WRITE;
			if (!(flags & PGPROP_nonexecutable)) vm_prot |= PROT_EXEC;
		}
	}
	bool operator==(const VirtualMemoryArea& other) const {
		return vm_start == other.vm_start && vm_end == other.vm_end && vm_flags == other.vm_flags &&
			vm_prot == other.vm_prot && vm_max_prot == other.vm_max_prot &&
			vm_type == other.vm_type && vm_mode == other.vm_mode &&
			vm_reservation == other.vm_reservation &&
			vfile == other.vfile && file_offset == other.file_offset;
	}
};

// Stack metadata from the main ELF that was actually loaded, including when PT_INTERP overrides IP.
struct ELFLoadInfo {
	ProcessCredentials credentials;
	uint64 content_version = 0;
	bool identity_change = false;
	stduint entry = 0;
	stduint phdr = 0;
	stduint phnum = 0;
	stduint phent = 0;
};

class _Comment(Kernel) ProcessBlock {
public: // Identity / Config
	stduint pid = 0;
	stduint parent_id = 0;
	inline stduint getID() { return pid; }
	stduint ring = 0;
private:
	friend class Userman;
	ProcessCredentials credentials{}; // Initialized before publishing the process.
	Mutex mutex_credentials;
	uint32 creation_mask = 0022;
public:
	enum class InterfaceType : byte {
		MCCA4,// x86 will only support MCCA4
		Linux,
		Win32,
	} interface_type = InterfaceType::MCCA4;

public: // Lifecycle
	uni::Atomic<int> ref_count = {1};
	enum class State : byte {
		Active = 0,
		Expiring,
		Hanging,// aka Zobmie, call exit()
		Invalid,
	} state = State::Active;
	stduint wait_for_pid = 0; // 0 for any, non-zero for specific
	inline bool isWaiting();
	stduint exit_status = 0;

public: // ProcessTree
	ProcessBlock* child_list_head = nullptr; // Head of children linked list
	ProcessBlock* sibling_next = nullptr;    // Next sibling in parent's children list

public: // Threads
	// Currently maintaining a main thread for default usages (and fallback),
	// further multi-thread implementations can maintain a vector / chain here.
	ThreadBlock* main_thread = nullptr;
	ThreadBlock* thread_list_head = nullptr;

public: // VirtualMemory
	#if CONFIG_ENABLE_MMU
	uni::Paging paging;
	Mutex mutex_mapping; // _TEMP: sysc_MMAP, sysc_SMAP, sysc_UMAP, MapPwcallPhysicalRange, CreateFork, Exet.
	stduint file_mapping_count = 0; // Protected by vfs_lock; zero before paging teardown.
	bool force_vma_release = false; // ReleaseAllVmas may detach a failed dirty page at exit/exec.
	#endif
	stduint heaptop = 0;
	stduint heapbtm = 0;// norm: max seg + 0x10000
	uni::Vector<VirtualMemoryArea> vmas; // List of virtual memory areas
	Spinlock vma_lock; // Spinlock protecting VMAs and page tables
	uni::Slice load_slices[8];// at most 8 slices, app-relative logical address

public: // VirtualMemory Operations
	#if CONFIG_ENABLE_MMU
	// Caller holds mutex_mapping and vma_lock.
	bool FindFreeVmaRange(stduint length, stduint& address);
	bool InsertVmaSorted(const VirtualMemoryArea& vma);
	// Caller holds mutex_mapping; these methods acquire vma_lock internally.
	bool ReplaceReservedVmaRange(const VirtualMemoryArea& vma);
	// Caller holds mutex_mapping; authorization finishes before executable pins or page-table changes.
	bool CanProtectVmaRange(stduint address, stduint length, stduint prot);
	bool ProtectVmaRange(stduint address, stduint length, stduint flags, stduint prot);
	bool UnmapVmaRange(stduint address, stduint length);
	bool ReleaseAllVmas();
	// ResolveVmaFault may acquire mutex_mapping; both methods acquire vma_lock internally. File I/O and page copying are performed without the spinlock.
	void* ResolveVmaFault(stduint address, VirtualMemoryAccess access, bool protection_fault,
		VmaFaultCause* cause = nullptr);
	void* EnsureVmaPage(stduint address, VirtualMemoryAccess access, VmaFaultCause* cause = nullptr);
	#endif
	// Caller holds mutex_mapping when MMU is enabled.
	void ReleaseLoadslices();

public: // Fileman
	MutexBlock<ProcFiles> fileman;
public: // UIConsole
	MutexBlock<Dnode*> focus_tty;
	MutexBlock<uni::Vector<SheetTrait*>> pforms;// should registered in global_layman

public: // Signals
	MutexBlock<ProcSignals> signals;

public: // Binding
	// Entries are addresses of atomic pointer slots, not owning references.
	MutexBlock<uni::Vector<uni::Atomic<pureptr_t>*>> bindings;// all these pointers will be set to nullptr when process exit
	// Caller retains this process; the slot stays alive until unbound or invalidated.
	bool BindReference(uni::Atomic<pureptr_t>* slot);
	// Unregister before destroying or rebinding the slot.
	void UnbindReference(uni::Atomic<pureptr_t>* slot);
	// Called outside scheduler_lock when exit begins and before final cleanup.
	void InvalidateBindings();
	
public:
	ProcessBlock() = default;
	auto Open(rostr pathname, int flags, stduint mode = 0666, int directory_fd = AT_FDCWD) -> stdsint;
	stdsint CreateDirectoryAt(int directory_fd, const char* path, stduint mode);
	auto OpenStandards(uni::Dnode* vtty = nullptr) -> bool;	
	auto Socket(stduint domain, stduint type, stduint protocol) -> stdsint;
	auto BindSocket(int fd, const uni::Network::SocketAddress* address, stduint length) -> stdsint;
	auto ConnectSocket(int fd, const uni::Network::SocketAddress* address, stduint length) -> stdsint;
	auto ListenSocket(int fd, stduint backlog) -> stdsint;
	auto AcceptSocket(int fd, uni::Network::SocketAddress* address, stduint* address_length) -> stdsint;
	auto SendSocket(int fd, const void* payload, stduint length, const uni::Network::SocketAddress* address) -> stdsint;
	auto RecvSocket(int fd, void* payload, stduint capacity,
		uni::Network::SocketAddress* address, stduint* address_length, stduint flags = 0) -> stdsint;
	auto Poll(syscall_pollfd_t* fds, stduint nfds, stdsint timeout) -> stdsint;
	auto GetSocketAddress(int fd, bool peer,
		uni::Network::SocketAddress* address, stduint* address_length) -> stdsint;
	auto SetSocketOption(int fd, stduint level, stduint option_name, int value) -> stdsint;
	auto GetSocketOption(int fd, stduint level, stduint option_name, int* value) -> stdsint;
	auto ShutdownSocket(int fd, stduint how) -> stdsint;
	auto Rdwt(bool wr_type, stduint fid, Slice slice) -> stduint;
	auto Close(int fid) -> bool;
	auto Seek(int fd, sint64 off, int whence) -> sint64;
	auto Dup2(int oldfd, int newfd) -> stdsint;
	auto Pipe(int pipefd[2]) -> stdsint;
	auto Fcntl(int fd, int cmd, stduint arg) -> stdsint;
	//
	static void Release(ProcessBlock* pb);
	static ProcessBlock* Acquire(stduint tid);
	static ProcessBlock* AcquireByPID(stduint pid);
	static ProcessBlock* AcquireActive(stduint tid);
	static ProcessBlock* AcquireActiveByPID(stduint pid);
};

struct DeviceEventQueue {
	static constexpr stduint Capacity = 8;
	static constexpr stduint OverflowCapacity = Capacity * 4;
	DeviceEvent storage[Capacity] = {};
	uni::Queue<DeviceEvent> pending = { storage, Capacity };
	DeviceEvent overflow[OverflowCapacity] = {};
	bool overflow_used[OverflowCapacity] = {};

	bool HasPending() {
		if (!pending.isEmpty()) return true;
		for0(i, OverflowCapacity) if (overflow_used[i]) return true;
		return false;
	}
};

// Releases text built with StrHeap; the thread name below is its only owner
struct MemFreeDeleter {
	void operator()(char* ptr) const { memf(ptr); }
};

class ThreadBlock {
public:
    alignas(16) NormalTaskContext context;// advanced TSS_t
    stduint tid = 0;
    ProcessBlock* parent_process = nullptr; 
	ThreadBlock* process_thread_next = nullptr;
	volatile stduint just_schedule = 0;// in fact a bool
	#if defined(_ARCH_ARM_ProfileM)
	ThreadBlock* cortexm_retire_next = nullptr;
	#endif
public:
	stduint stack_size = 0;
	byte* stack_lineaddr = nullptr;// [linear] ring3 bottom of stack
	// stack_levladdr: use phyzik. Because 0xFFFFFFFFC0001000ull or 0xFFC01000 is mapped to this.
	byte* stack_levladdr = nullptr;// [phyzik] ring0, may be 0 or same with stack_lineaddr for ring0 task 
	
	sint8 priority = 0; // -16..-1 (Realtime RT) and 0..15 (Timeslice)
	uint8 time_slice = 0; // execution time left for timeslice mode
	bool is_expired = false; // true if task has expended its timeslice in the current epoch
	uni::UniquePtr<char, MemFreeDeleter> name;
public _Comment(State):
	enum class State : byte {
		Running = 0,
		Ready,
		Pended,
		Uninit,
		Exited,
		Hanging,
		Invalid,
	} state = State::Uninit;
	inline bool isWaiting() {
		return state == State::Pended &&
			(_IMM(block_reason) & _IMM(BlockReason::BR_Waiting));
	}
	enum BlockReason : uint32 {
		BR_None = 0,
		BR_Resting = 0b1,
		BR_SendMsg = 0b10,
		BR_RecvMsg = 0b100,
		BR_Waiting = 0b1000,
		BR_Exiting = 0b10000,
		BR_Lock = 0b100000,
		BR_SendPipe = 0b1000000,
		BR_RecvPipe = 0b10000000,
		BR_SendSock = 0b100000000,
		BR_RecvSock = 0b1000000000,
		BR_Stopped = 0b10000000000,
	} block_reason = BlockReason::BR_None;
	static constexpr uint32 BR_IPC = BR_SendMsg | BR_RecvMsg;
	static constexpr uint32 BR_Interruptible = BR_Resting | BR_Waiting | BR_IPC |
		BR_SendPipe | BR_RecvPipe | BR_SendSock | BR_RecvSock | BR_Stopped;
	BlockReason pending_wake = BlockReason::BR_None;
	void Block(BlockReason reason);
	void Unblock(BlockReason reason);
	ThreadBlock* queue_state_prev = nullptr, * queue_state_next = nullptr;// for ready queue
	//
	stduint processor_id = 0;// running on which cpu core
	stduint ring_coreid = CORE_ID_INVALID;
	stduint first_run_cpu = CORE_ID_INVALID;
	bool has_run_once = false;
	stduint exit_status = 0;
	bool is_detached = false;
	stduint futex_wait_addr = 0;
	uni::Queue<ThreadBlock*> join_wait_queue;
public: // _Comment(Syscomm)
	CommMsg* unsolved_msg = nullptr;
	bool unsolved_msg_from_kernel = false;
	ThreadBlock* send_to_whom = nullptr;// nullptr for none (cannot comm with base-kernel)
	ThreadBlock* recv_fo_whom = nullptr;// nullptr for none, ANYPROC for anyone, INTRUPT for rupt
	stduint wait_rupt_no = 0;// equals vector plus one. 0 for none, 1 for ZeroException...
	// if B->A, C->A. Then: A.qhead = B, B.qnext = C, C.qnext = none
	ThreadBlock* queue_send_queuehead = nullptr;// nullptr for none
	ThreadBlock* queue_send_queuenext = nullptr;
	// everyone waiting on this thread (specific-peer recv): prepend-linked
	ThreadBlock* queue_wait_queuehead = nullptr;
	ThreadBlock* queue_wait_queuenext = nullptr;
	uni::PipeChannel* pipe_wait_channel = nullptr;
	uni::PipeChannel* pipe_io_channel = nullptr;
	ThreadBlock* pipe_wait_prev = nullptr;
	ThreadBlock* pipe_wait_next = nullptr;
	Dchain async_messages;
	DeviceEventQueue* device_events = nullptr;
public: // _Comment(Statistics)
	stduint max_linestack_usage = 0;
	stduint max_phyzstack_usage = 0;
#if CONFIG_DEBUG_STACKSIZE
	inline void ObserveStackPointer(stduint sp, bool linear) {
		byte* stack = linear ? stack_lineaddr : stack_levladdr;
		if (!stack || !stack_size) return;
		const stduint base = _IMM(stack);
		if (sp < base || sp - base > stack_size) return;
		stduint& maximum = linear ? max_linestack_usage : max_phyzstack_usage;
		const stduint usage = stack_size - (sp - base);
		if (usage > maximum) maximum = usage;
	}
#endif
public:
	inline stduint getID() const { return tid; }
public: // _Comment(Signals)
	_POSIX_sigset_t pending_signals; // Bitmask of waiting signals
	_POSIX_sigset_t blocked_signals; // Bitmask of masked signals
	stduint sas_sp = 0;       // Alternate signal stack pointer
	stduint sas_size = 0;     // Alternate signal stack size
public: // Systime
	// Assigned before publication and retained independently by thread-targeted timers.
	uni::SharedPtr<ThreadTimerState> timer_state;
};

#include "taskman/context.hpp"

inline bool ProcessBlock::isWaiting() {
	return main_thread &&
		(_IMM(main_thread->block_reason) & _IMM(ThreadBlock::BlockReason::BR_Waiting));
}

class Taskman {
	#ifdef _MCU_STM32
	static const stduint DEFAULT_STACK_SIZE = 0x4000;
	#else
	static const stduint DEFAULT_STACK_SIZE = 0x10000;// 0xE000
	#endif

public:
	static stduint PCU_CORES;
	#if (_MCCA & 0xFF00) == 0x8600 || (defined(_ARCH_ARM_ProfileA) && __BITS__ == 32)
	static PERCORE* PCU_CORES_PERCORE[PCU_CORES_MAX];
	#endif
	static inline ThreadBlock*& current_thread(stduint cpuid) {
		#if (_MCCA & 0xFF00) == 0x8600 || (defined(_ARCH_ARM_ProfileA) && __BITS__ == 32)
		if (!PCU_CORES_PERCORE[cpuid]) {
			static ThreadBlock* dummy = nullptr;
			dummy = nullptr;
			return dummy;
		}
		return PCU_CORES_PERCORE[cpuid]->current_thread;
		#else
		return PCU_CORES_current_thread[cpuid];
		#endif
	}
	static inline ThreadBlock*& idle_thread(stduint cpuid) {
		#if (_MCCA & 0xFF00) == 0x8600 || (defined(_ARCH_ARM_ProfileA) && __BITS__ == 32)
		if (!PCU_CORES_PERCORE[cpuid]) {
			static ThreadBlock* dummy = nullptr;
			dummy = nullptr;
			return dummy;
		}
		return PCU_CORES_PERCORE[cpuid]->idle_thread;
		#else
		return PCU_CORES_idle_thread[cpuid];
		#endif
	}
	static inline ThreadBlock* volatile& switching_out_threads(stduint cpuid) {
		#if (_MCCA & 0xFF00) == 0x8600 || (defined(_ARCH_ARM_ProfileA) && __BITS__ == 32)
		if (!PCU_CORES_PERCORE[cpuid]) {
			static ThreadBlock* volatile dummy = nullptr;
			dummy = nullptr;
			return dummy;
		}
		return PCU_CORES_PERCORE[cpuid]->switching_out_thread;
		#else
		return PCU_CORES_switching_out_threads[cpuid];
		#endif
	}
public:// Gen.2
	static Dchain chain;// [ArrayT] ordered by pid
	static stduint min_available_pid;// in chain
	static Dnode* min_available_left;// in chain
	
	static stduint min_available_tid;// in threads
public:// for local core
	#if _MCCA == 0x8632 || _MCCA == 0x8664
	// APs must bind their processor-local ID before logging, acquiring locks or enabling interrupts.
	static void InitializeCurrentCoreId(stduint core_id);
	#endif
	static stduint getID();// get core id
	static ThreadBlock* CurrentTB() {
		return current_thread(getID());
	}
	static ProcessBlock* CurrentPB() {
		auto th = CurrentTB();
		return th ? th->parent_process : nullptr;
	}
	static stduint  CurrentTID() {
		auto th = CurrentTB();
		return th ? th->tid : (stduint)~1ull;
	}
	static stduint  CurrentPID() {
		auto pb = CurrentPB();
		return pb ? pb->pid : (stduint)~1ull;
	}
public:
	static Dchain thchain;
	// static Dnode* min_available_thleft;
public:
	static auto
		Initialize(stduint cpuid = 0) -> void;
	static auto
		Append(ProcessBlock* task) -> bool;
	static auto
		AppendThread(ThreadBlock* task) -> bool;
	static auto
		Locate(stduint taskid) -> ProcessBlock*;
	static auto
		LocateThread(stduint tid) -> ThreadBlock*;
	// Called by kernel timer registration without holding another spinlock.
	static uni::SharedPtr<ThreadTimerState> AcquireThreadTimerState(stduint tid);
	static bool UnblockThread(stduint tid, ThreadBlock::BlockReason reason);
	#if (_MCCA & 0xFF00) == 0x8600
	// Register/block and validate/wake under scheduler_lock; timer callbacks carry no stack pointers.
	static bool PrepareStorageWait(Devs::StorageWaitContext& wait, Devs::StorageWaiter& waiter,
		ThreadBlock* thread, uint32 observed);
	// lock=false is only for thread destruction while scheduler_lock is already held.
	static void CancelStorageWait(stduint tid, bool lock = true);
	static void NotifyStorageWait(Devs::StorageWaitContext& wait, stduint tid);
	static void WakeStorageWait(stduint generation);
	#endif
public:
	// ring:
	// - Intel: 0 1 2 3
	// - RISCV: Mach3 Supe1 User0
	static auto// newProcess (BIN)
		Create(void* entry, byte ring, bool append = true) -> ProcessBlock*;
	static auto _TODO// newProcess (auto check)
		CreateFormat(BlockTrait* source, byte ring) -> ProcessBlock*;
	static auto// newProcess (ELF)
		CreateELF(BlockTrait* source, byte ring, bool append = true) -> ProcessBlock*;
	static auto// newProcess
		CreateFork(ProcessBlock* parent, const CallgateFrame* frame) -> ProcessBlock*;
	static auto// newProcess from file
		CreateFile(const char* path,
			byte ring, stduint parent, uni::vfs_dentry* base = nullptr, bool append = true
		) -> ProcessBlock*;

	static auto
		ExitCurrent(stduint code) -> bool;// call by syscall but taskman
public:// taskman
	// Only for images that have not been added to the process or thread chains.
	static void DiscardUnstartedProcess(ProcessBlock* process);
	static void Idle();
	static bool
		Exit(ProcessBlock* pb, stdsint exit_code);
	static stdsint Wait(ProcessBlock* pb, stduint target_pid = 0);// 0 for any child
	static auto
		Exec(ProcessBlock* caller, rostr usr_fullpath, char** usr_argv, char** usr_envp) -> ProcessBlock*;
	static auto// aka POSIX-EXECV
		Exet(ProcessBlock* caller, rostr usr_fullpath, char** usr_argv, char** usr_envp) -> ProcessBlock*;
public:// threads
	static stdsint CreateThread(ProcessBlock* pb, stduint entry, stduint arg, stduint stack_top);
	static stduint CurrentThreadId();
	static void YieldThread();
	static bool ExitThread(stduint code);
	static stdsint JoinThread(stduint tid, stduint usr_status);
	static stdsint DetachThread(stduint tid);
	static stdsint Futex(stduint addr, stduint op, stduint val);
public:// schedule
	static auto Schedule(bool omit_slice = false) -> void;// Timer using
	struct ReadyQueue {
		ThreadBlock* head = nullptr, * tail = nullptr;
	};
	static ReadyQueue priority_queues[32];
	static ReadyQueue expired_queues[32];
	static unsigned int ready_bitmap;
	static unsigned int expired_bitmap;

	static void EnqueueReady(ThreadBlock* pb, bool lock = true);
	static void DequeueReady(ThreadBlock* pb, bool lock = true);
	static void EnqueueExpired(ThreadBlock* pb, bool lock = true);
	static ThreadBlock* PickNext();
	static void SleepAndRelease(Spinlock* lk);
	#if defined(_ARCH_ARM_ProfileM)
	static void ReapRetiredCortexMThreads();
	#endif
	#if _MCCA == 0x8632
	static void SendTLBShootdownIPI(stduint core_id);
	static void SendRescheduleIPI(stduint core_id);
	static void SendWakeIPI(stduint core_id);
	#endif
public:
	static auto// return a all-zero ProcessBlock
		AllocateTask() -> ProcessBlock*;
	static auto
		AllocateThread() -> ThreadBlock*;
	static void
		DestroyThread(ThreadBlock* th);
	static void
		DumpTask(ProcessBlock*);

public:// x86_64
	static void
		SetSegment(NormalTaskContext* ntc);
public:// ELF
	static bool
		CreateELF_Carry(char* vaddr, stduint mem_length, BlockTrait* source, uint64 file_offset, uint64 file_size, Paging& pg, byte* buffer, bool executable, bool writable, bool user);
	// static bool
	// 	RelocatePIE(BlockTrait* source, const ELF_Header_t& header, stduint load_bias, Paging& pg, byte* block_buffer);
public:
	static auto
		SetupStack(ProcessBlock* pb, ProcessBlock* parent, char** usr_argv, char** usr_envp, stduint entry, stduint phdr, stduint phnum, stduint phent) -> stduint;
	static auto
		CreatePaging(ProcessBlock* ppb, byte ring, stduint stack_norm) -> stduint;
};
class Coreman {
public:
	static auto
		Initialize() -> void;// called by Bootstrap Processor

public: //// ---- POWER MANAGER ---- ////
	static void Shutdown();
	static void Reboot();
};
#endif

enum class TaskmanMsg : stduint {
	TEST,
	EXIT,
	FORK,
	WAIT,
	EXEC,
	EXET,
};

#ifndef _ACCM

// return zero for success
int msg_send(ThreadBlock* fo, stduint to, _Comment(vaddr) CommMsg* msg, bool msg_in_kernel, bool is_async = false);
int msg_recv(ThreadBlock* to, stduint fo, _Comment(vaddr) CommMsg* msg, bool msg_in_kernel);

void msg_cleanup_thread(ThreadBlock* th, bool dying);
void UnlinkWaitEntry(ThreadBlock* th);
void rupt_proc(stduint tid, stduint rupt_no);
bool device_event_prepare(ThreadBlock* thread);
void device_event_release(ThreadBlock* thread);
bool device_event_proc(stduint tid, const DeviceEvent& event);
void device_event_cancel(stduint tid, stduint device_handle, uint32 generation);
#if (_MCCA & 0xFF00) == 0x8600
bool device_interrupt_bind(stduint owner_pid, stduint owner_tid,
	uint32 device_handle, uint32 source, uint8 vector, uint32* generation = nullptr);
void device_interrupt_proc(stduint vector);
bool device_interrupt_retry(stduint vector);
bool device_interrupt_ack(stduint owner_pid, stduint owner_tid, const DeviceEvent& event);
#endif

inline static stduint syssend(stduint to_whom, const void* msgaddr, stduint bytlen, stduint type = 0, bool from_kernel = true)
{
	struct CommMsg msg = { };
	msg.data.address = _IMM(msgaddr);
	msg.data.length = bytlen;
	msg.type = type;
	auto th = Taskman::CurrentTB();

	if (!th) {
		plogerro("syssend: null CurrentTB");
		return 1;
	}

	stduint ret = msg_send(th, to_whom, &msg, from_kernel, false);
	return ret;
}
inline static stduint syssend_async(stduint to_whom, const void* msgaddr, stduint bytlen, stduint type = 0, bool from_kernel = true)
{
	struct CommMsg msg = { };
	msg.data.address = _IMM(msgaddr);
	msg.data.length = bytlen;
	msg.type = type;
	auto th = Taskman::CurrentTB();

	if (!th) {
		plogerro("syssend_async: null CurrentTB");
		return 1;
	}

	stduint ret = msg_send(th, to_whom, &msg, from_kernel, true);
	if (th->state == ThreadBlock::State::Pended) {
		Taskman::Schedule(true);
	}
	return ret;
}
inline static stduint sysrecv(stduint fo_whom, void* msgaddr, stduint bytlen, stduint* type = NULL, stduint* src = NULL, bool from_kernel = true)
{
	struct CommMsg msg = { };
	msg.data.address = _IMM(msgaddr);
	msg.data.length = bytlen;
	if (type) msg.type = *type;
	if (src) msg.src = *src;
	auto th = Taskman::CurrentTB();

	if (!th) {
		plogerro("sysrecv: null CurrentTB");
		return 1;
	}

	stduint ret = msg_recv(th, fo_whom, &msg, from_kernel);
	if (type) *type = msg.type;
	if (src) *src = msg.src;
	return ret;
}
inline static stduint syssdrv(stduint whom, void* msgaddr, stduint bytlen, stduint* type = NULL)
{
	auto a = syssend(whom, msgaddr, bytlen, type ? *type : 0);
	return sysrecv(whom, msgaddr, bytlen, type);
}

#if CONFIG_ENABLE_MMU
static inline void* SeekAddress(ProcessBlock* pb, stduint addr, bool from_kernel) {
	#if (_MCCA & 0xFF00) == 0x1000 // M-RISCV
	void* ptr = from_kernel ? (void*)addr : (void*)pb->paging[addr];
	#else
	uni::Paging* pag = from_kernel ? &kernel_paging : &pb->paging;
	void* ptr = (*pag)[addr];
	#endif
	// if (_IMM(ptr) == ~_IMM0) plogerro("SeekAddress: null ptr");
	return _IMM(ptr) != ~_IMM0 ? ptr : nullptr;
}
#else
#define SeekAddress(pb, addr, from_kernel) ((void*)addr)
#endif

extern "C" void* kernel_prefault_page(ProcessBlock* pb, stduint addr, bool write = false);
extern "C" stduint sys_kill(stduint pid, int sig, stduint tid);

// Callers preflight user pages before entering a spinlock or vfs_lock.
// The prepared variant only checks already-present PTEs before copying.
stduint MccaMemCopyPPrepared(
	void* dest, ProcessBlock* pd, bool dker,
	const void* sors, ProcessBlock* ps, bool sker,
	size_t n);

static inline stduint MccaMemCopyP(
	void* dest, ProcessBlock* pd, bool dker,
	const void* sors, ProcessBlock* ps, bool sker,
	size_t n) {
	#if CONFIG_ENABLE_MMU
	if (ps && !sker && !PrepareUserBuffer(ps, (stduint)sors, n, false)) return 0;
	for (unsigned retry = 0; retry < 4; retry++) {
		if (pd && !dker && !PrepareUserBuffer(pd, (stduint)dest, n, true))
			return 0;
		const stduint copied = MccaMemCopyPPrepared(dest, pd, dker,
			sors, ps, sker, n);
		if (copied || !n) return copied;
	}
	return 0;
	#else
	return MccaMemCopyPPrepared(dest, pd, dker, sors, ps, sker, n);
	#endif
}

// Capacity includes NUL; empty strings succeed. A null destination measures. May fault; call without a spinlock or vfs_lock; error reports a negative errno.
bool MccaStrCopyP(char* destination, stduint capacity, const char* source, ProcessBlock* process,
	stduint* length = nullptr, stdsint* error = nullptr);


#endif

#endif
