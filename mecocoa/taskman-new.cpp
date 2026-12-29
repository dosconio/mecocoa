// ASCII g++ TAB4 LF
// AllAuthor: @dosconio, @ArinaMgk
// ModuTitle: Demonstration - ELF32-C++ x86 Bare-Metal
// Copyright: Dosconio Mecocoa, BSD 3-Clause License
#include "../include/mecocoa.hpp"
#include "../include/handler.hpp"
#include <c/format/ELF.h>
#include "../include/filesys.hpp"
#include "../include/sysinfo.hpp"
#if defined(_ARCH_ARM_ProfileA) && __BITS__ == 32 && CONFIG_ENABLE_MMU
#include <c/proctrl/ARM/cortex_a7.h>
#endif
#if CONFIG_ENABLE_MMU
namespace uni {
	bool RegisterSharedFileAlias(vfs_inode* inode, uint64 file_offset,
		ProcessBlock* process, stduint address, stduint physical_address);
	bool CloneExecutableImagePin(ProcessBlock* parent, ProcessBlock* child);
	void UnpinExecutableImage(ProcessBlock* process);
}
#endif
#if !CONFIG_ENABLE_MMU
static inline stduint _taskman_strcopy(char* dest, const char* sors, stduint length) {
	if (!length) return 0;
	StrCopyN(dest, sors, length - 1);
	dest[length - 1] = 0;
	return StrLength(dest);
}
#define MemCopyP(a,b,c,d,e) (MemCopyN(a,c,e), _IMM(e))
#define StrCopyP(a,b,c,d,e) _taskman_strcopy(a,c,e)
#endif

static bool CopyUserStringPointer(stduint& value, char** array,
	stduint index, ProcessBlock* process) {
	if (!array || !process || index > (~_IMM0 - (stduint)array) / sizeof(stduint))
		return false;
	const stduint address = (stduint)array + index * sizeof(stduint);
	value = 0;
	return MccaMemCopyP(&value, nullptr, true,
		(const void*)address, process, false, sizeof(value)) == sizeof(value);
}

#if (_MCCA & 0xFF00) == 0x8600
extern "C" {
	void* higher_stacks[PCU_CORES_MAX] = {};// when 1 core 1 stack
	void* ring3_iret_stacks[PCU_CORES_MAX] = {};
	#if _MCCA == 0x8664
	alignas(16) byte x64_transition_recovery_stack[0x4000];
	#endif
}
#endif

struct AuxVector {
	stduint type;
	stduint value;
};

stduint Taskman::SetupStack(ProcessBlock* pb, ProcessBlock* parent, char** usr_argv, char** usr_envp, stduint entry, stduint phdr, stduint phnum, stduint phent) {
	KASSERT(pb != nullptr && pb->main_thread != nullptr);
	stduint argc = 0, envc = 0;
	stduint str_len = 0;
	stduint* argv_ptrs = nullptr, * envp_ptrs = nullptr;

	auto count_and_size = [&](char** usr_ptr, stduint& count) -> bool {
		if (!usr_ptr) return true;
		while (true) {
			stduint ptr;
			if (count >= pb->main_thread->stack_size / sizeof(stduint) ||
				!CopyUserStringPointer(ptr, usr_ptr, count, parent)) return false;
			if (!ptr) break;
			stduint len = 0;
			if (!MccaStrCopyP(nullptr, PAGE_SIZE, (rostr)ptr,
				parent, &len)) return false;
			if (str_len >= pb->main_thread->stack_size ||
				len >= pb->main_thread->stack_size - str_len) return false;
			str_len += len + 1;
			count++;
		}
		return true;
	};

	// Check if we should inject default environment variables for non-ring0 user space task
	bool use_default_env = false;
	if (pb->ring == RING_U) {
		stduint temp_envc = 0;
		if (usr_envp) {
			stduint ptr = 0;
			if (!CopyUserStringPointer(ptr, usr_envp, 0, parent)) return 0;
			if (ptr) {
				temp_envc = 1;
			}
		}
		if (temp_envc == 0) {
			use_default_env = true;
		}
	}

	if (!count_and_size(usr_argv, argc)) return 0;
	String default_path_env;
	String default_vrpath_env;
	String default_volumepath_env;
	String default_host_env;
	if (use_default_env) {
		default_host_env = String::newFormat("HOST=%s", Sysinfo::GetHostName().reference());
		const auto& runtime_root = Filesys::GetSystemRuntimeRootPath();
		if (runtime_root.getByteCount()) {
			default_path_env = String::newFormat("PATH=/md0:%s/apps", runtime_root.reference());
			default_vrpath_env = String::newFormat("VRPATH=%s", runtime_root.reference());
		} else {
			default_path_env = "PATH=/md0";
		}
		const auto& volume_root = Filesys::GetSystemVirtualRootPath();
		if (volume_root.getByteCount())
			default_volumepath_env = String::newFormat("VOLUMEPATH=%s", volume_root.reference());
		envc = 4;
		if (default_vrpath_env.getByteCount()) envc++;
		if (default_volumepath_env.getByteCount()) envc++;
		str_len += StrLength("?=0") + 1 + StrLength(default_path_env.reference()) + 1 + StrLength("USER=root") + 1;
		str_len += default_host_env.getByteCount() + 1;
		if (default_vrpath_env.getByteCount()) str_len += default_vrpath_env.getByteCount() + 1;
		if (default_volumepath_env.getByteCount()) str_len += default_volumepath_env.getByteCount() + 1;
	} else {
		if (!count_and_size(usr_envp, envc)) return 0;
	}

	constexpr stduint auxc = 11; // PHDR, PHENT, PHNUM, PAGESZ, ENTRY, UID, EUID, GID, EGID, SECURE, NULL
	const stduint max_ptrs = pb->main_thread->stack_size / sizeof(stduint);
	const stduint fixed_ptrs = 1 + 1 + 1 + auxc * 2;
	if (max_ptrs < fixed_ptrs || argc > max_ptrs - fixed_ptrs ||
		envc > max_ptrs - fixed_ptrs - argc) return 0;
	stduint ptr_count = 1 + (argc + 1) + (envc + 1) + (auxc * 2); // argc, argv[], envp[], auxv[]
	if (str_len > pb->main_thread->stack_size - ptr_count * sizeof(stduint) ||
		ptr_count * sizeof(stduint) + str_len >
			pb->main_thread->stack_size - 15) return 0;
	stduint total_len = ptr_count * sizeof(stduint) + str_len;
	total_len = (total_len + 15) & ~15; // Align

	byte* temp_buf = new byte[total_len];
	if (!temp_buf) return 0;
	MemSet(temp_buf, 0, total_len);

	stduint* ptr_area = (stduint*)temp_buf;
	char* str_area = (char*)(temp_buf + ptr_count * sizeof(stduint));

	stduint new_sp = (stduint)pb->main_thread->stack_lineaddr + pb->main_thread->stack_size - total_len;
	new_sp &= ~0xFlu;
	stduint delta = new_sp;

	*ptr_area++ = argc;
	auto copy_strings = [&](char** usr_ptr, stduint count) -> bool {
		for (stduint i = 0; i < count; i++) {
			stduint ptr;
			if (!CopyUserStringPointer(ptr, usr_ptr, i, parent) || !ptr)
				return false;
			char* dest = str_area;
			stduint len = 0;
			const stduint remaining = (stduint)(temp_buf + total_len - (byte*)str_area);
			if (!MccaStrCopyP(dest, minof(remaining, _IMM(PAGE_SIZE)),
				(rostr)ptr, parent, &len)) return false;
			*ptr_area++ = delta + (stduint)((byte*)dest - temp_buf);
			str_area += len + 1;
		}
		*ptr_area++ = 0; // NULL terminator
		return true;
	};

	if (!copy_strings(usr_argv, argc)) {
		free(temp_buf);
		return 0;
	}
	if (use_default_env) {
		const char* defaults[6] = {
			"?=0", default_path_env.reference(), "USER=root",
			default_host_env.reference(), nullptr, nullptr
		};
		stduint default_count = 4;
		if (default_vrpath_env.getByteCount()) defaults[default_count++] = default_vrpath_env.reference();
		if (default_volumepath_env.getByteCount()) defaults[default_count++] = default_volumepath_env.reference();
		for (stduint i = 0; i < default_count; i++) {
			char* dest = str_area;
			stduint len = StrLength(defaults[i]);
			if (len >= (stduint)(temp_buf + total_len - (byte*)str_area)) {
				free(temp_buf);
				return 0;
			}
			StrCopy(dest, defaults[i]);
			*ptr_area++ = delta + (stduint)((byte*)dest - temp_buf);
			str_area += len + 1;
		}
		*ptr_area++ = 0; // NULL terminator
	} else {
		if (!copy_strings(usr_envp, envc)) {
			free(temp_buf);
			return 0;
		}
	}

	// ELF relative
	auto add_aux = [&](stduint type, stduint val) {
		*ptr_area++ = type;
		*ptr_area++ = val;
	};
	add_aux(AT_PHDR, phdr);
	add_aux(AT_PHENT, phent);
	add_aux(AT_PHNUM, phnum);
	add_aux(AT_PAGESZ, 4096);
	add_aux(AT_ENTRY, entry);
	const auto identity = Userman::GetCredentials(*pb);
	add_aux(AT_UID, identity.real.uid);
	add_aux(AT_EUID, identity.efct.uid);
	add_aux(AT_GID, identity.real.gid);
	add_aux(AT_EGID, identity.efct.gid);
	add_aux(AT_SECURE, identity.real.uid != identity.efct.uid || identity.real.gid != identity.efct.gid);
	add_aux(AT_NULL, 0);

	const stduint copied = MemCopyP((void*)new_sp, pb->paging,
		temp_buf, kernel_paging, total_len);
	free(temp_buf);
	if (copied != total_len) return 0;
	return new_sp;
}

#if (_MCCA & 0xFF00) == 0x8600
#include "../archits/x86and64/arch-taskman-new.hpp"
#endif

static int ProcCmp(pureptr_t a, pureptr_t b) {
	return treat<ProcessBlock>(((Dnode*)a)->offs).pid -
	treat<ProcessBlock>(((Dnode*)b)->offs).pid;
}

#if CONFIG_ENABLE_MMU
static void _Mapping_Core_Stack(Paging& paging) {
	#if _MCCA == 0x8632 || _MCCA == 0x8664
	auto stacks = (_MCCA == 0x8632) ? ring3_iret_stacks : higher_stacks;
	for0(cpu_i, Taskman::PCU_CORES) {
		if (!stacks[cpu_i]) continue;
		const stduint vaddr = TRANSITION_STACK_BASE - cpu_i * TRANSITION_STACK_SIZE;
		paging.Map(vaddr, _IMM(stacks[cpu_i]), TRANSITION_STACK_SIZE,
			PAGESIZE_4KB, PGPROP_present | PGPROP_writable);
	}

	#elif (_MCCA & 0xFF00) == 0x1000
	// M-MCCA need not map kernel
	// S-MCCA need map kernel (TODO)
	#endif
}
stduint Taskman::CreatePaging(ProcessBlock *ppb, byte ring, stduint stack_norm) {
	// [PHINA]: should include LDT in Paging if use jmp-tss: pb->paging.Map(_IMM(page), _IMM(page), allocsize, PAGESIZE_4KB, PGPROP_present | PGPROP_writable);
	// keep 0x00000000 default empty page
	#if (_MCCA & 0xFF00) == 0x8600
	if (ring != RING_M) {
		ppb->paging.Reset();
		// stack
		ppb->paging.Map(_IMM(ppb->main_thread->stack_lineaddr), (stack_norm), ppb->main_thread->stack_size, PAGESIZE_4KB, PGPROP_present | PGPROP_writable | PGPROP_user_access);
		//
		#if   _MCCA == 0x8632
		ppb->paging.Map(0x80000000, 0x00000000, 0x04000000, PAGESIZE_ANY, PGPROP_present | PGPROP_writable);
		// pb->paging.Map(0x80000000, 0x00000000, kernel_size, true, _Comment(R0) false);// should include LDT
		#elif _MCCA == 0x8664
		ppb->paging.Map(0x0000FFFFC0000000ull,
			0x0000000000000000ull, 0x1000,
			PAGESIZE_4KB, PGPROP_present | PGPROP_writable
		);
		ppb->paging.Map(0x0000FFFFC0010000ull,
			0x0000000000010000ull, _IMM1S(PAGESIZE_2MB) - 0x10000,
			PAGESIZE_4KB, PGPROP_present | PGPROP_writable
		);
		ppb->paging.Map(0x0000FFFFC0000000ull + _IMM1S(PAGESIZE_2MB),
			0x0000000000000000ull + _IMM1S(PAGESIZE_2MB),
			0x40000000ull - 2 * _IMM1S(PAGESIZE_2MB),
			PAGESIZE_2MB, PGPROP_present | PGPROP_writable
		);// High Part
		for0(cpu_i, PCU_CORES_MAX) {
			if (!Taskman::PCU_CORES_PERCORE[cpu_i]) continue;
			ppb->paging.Map(
				PERCORE_VBASE + cpu_i * PERCORE_STRIDE,
				_IMM(Taskman::PCU_CORES_PERCORE[cpu_i]),
				PERCORE_STRIDE,
				PAGESIZE_4KB,
				PGPROP_present | PGPROP_writable
			);
		}
		#endif

		if (!Handler::MapEntries(ppb->paging)) return 0;
		_Mapping_Core_Stack(ppb->paging);
	}
	else {
		ppb->paging.root_level_page = (PageEntry*)getCR3();
	}
	return _IMM(ppb->paging.root_level_page);

	#elif (_MCCA & 0xFF00) == 0x1000
	ppb->paging.Reset();
	// stack
	ppb->paging.Map(_IMM(ppb->main_thread->stack_lineaddr), _IMM(stack_norm), ppb->main_thread->stack_size, PAGESIZE_4KB, PGPROP_present | PGPROP_writable | PGPROP_user_access);
	ppb->paging.Map(0x80000000, 0x80000000, 0x01000000, PAGESIZE_4KB, 
                PGPROP_present | PGPROP_writable);
	return ppb->paging.MakeSATP();

	#elif defined(_ARCH_ARM_ProfileA) && __BITS__ == 32
	if (ring == RING_M) {
		ppb->paging.root_level_page = kernel_paging.root_level_page;
		return _IMM(ppb->paging.root_level_page);
	}
	stduint ttbcr;
	__get_CP(15, 0, ttbcr, 2, 0, 2);
	// The A7 bring-up uses one full short-descriptor TTBR0 address space.
	if (ttbcr != 0) return 0;
	ppb->paging.Reset();
	if (!ppb->paging.root_level_page || !kernel_paging.root_level_page) return 0;
	stduint ctr;
	// ARM ARM DDI 0406C: CTR.DminLine gives the cache-line size in words.
	__get_CP(15, 0, ctr, 0, 0, 1);
	const stduint line_size = stduint(4) << ((ctr >> 16) & 15u);
	for (stduint index = 0; index < 4096; index++) {
		PageEntry inherited = kernel_paging.root_level_page[index];
		if (inherited.isTable(1)) {
			auto* table = (PageEntry*)mempool.allocate(0x1000, PAGESIZE_4KB);
			if (!table) return 0;
			MemCopyN(table, (void*)inherited.getAddress(1), 0x400);
			inherited.l1p_table_entry.address = _IMM(table) >> 10;
			for (stduint offset = 0; offset < 0x400; offset += line_size)
				__set_DCCMVAC(uint32(_IMM(table) + offset));
		}
		ppb->paging.root_level_page[index] = inherited;
	}
	if (!ppb->paging.Map(_IMM(ppb->main_thread->stack_lineaddr), stack_norm,
		ppb->main_thread->stack_size, PAGESIZE_4KB,
		PGPROP_present | PGPROP_writable | PGPROP_user_access |
		PGPROP_nonexecutable | PGTYPE_writeback)) return 0;
	for (stduint offset = 0; offset < 0x4000; offset += line_size)
		__set_DCCMVAC(uint32(_IMM(ppb->paging.root_level_page) + offset));
	__DSB();
	return _IMM(ppb->paging.root_level_page);

	#endif
	return nil;
}
#endif

extern stduint kernel_stack_top_cpu0[];
#if _MCCA == 0x8632
extern "C" byte kernel_stack[];
#endif
void Taskman::Initialize(stduint cpuid) {
	#if (_MCCA & 0xFF00) == 0x8600
	SetPercoreFore(cpuid);
	#endif// (_MCCA & 0xFF00) == 0x8600
	#if defined(_ARCH_ARM_ProfileM) || (defined(_ARCH_ARM_ProfileA) && __BITS__ == 32)
	PCU_CORES = 1;// single core
	#endif
	#if defined(_ARCH_ARM_ProfileA) && __BITS__ == 32
	auto percore = (PERCORE*)mempool.allocate(sizeof(PERCORE), 3);
	if (!percore || percore == (PERCORE*)~_IMM0) {
		printlog(_LOG_FATAL, "Taskman: cannot allocate Cortex-A per-core state");
		while (true) HALT();
	}
	MemSet(percore, 0, sizeof(PERCORE));
	PCU_CORES_PERCORE[cpuid] = percore;
	percore->svc_stack_size = HIGHER_STACK_SIZE;
	percore->svc_stack = (byte*)mempool.allocate(percore->svc_stack_size, 3);
	if (!percore->svc_stack || percore->svc_stack == (byte*)~_IMM0) {
		printlog(_LOG_FATAL, "Taskman: cannot allocate Cortex-A bootstrap SVC stack");
		while (true) HALT();
	}
	#endif

	#if (_MCCA & 0xFF00) != 0x8600 && !(defined(_ARCH_ARM_ProfileA) && __BITS__ == 32)
	static PERCORE core_records[PCU_CORES_MAX] = {};
	if (!PCU_CORES) PCU_CORES = 1;
	for0(cpu_i, PCU_CORES) PCU_CORES_PERCORE[cpu_i] = &core_records[cpu_i];
	#endif

	// register kernel as pid 0
	auto kernel_task = AllocateTask();
	auto kernel_thread = AllocateThread();
	if (!kernel_task || !kernel_thread) {
		printlog(_LOG_FATAL, "Taskman: cannot allocate bootstrap task or thread");
		while (true) HALT();
	}
	kernel_task->main_thread = kernel_thread;
	kernel_task->thread_list_head = kernel_thread;
	kernel_thread->parent_process = kernel_task;

	min_available_left = chain.Append(kernel_task);
	// min_available_thleft = thchain.Append(kernel_thread);
	kernel_task->state = ProcessBlock::State::Active;
	#if CONFIG_ENABLE_MMU
	kernel_task->paging.root_level_page = kernel_paging.root_level_page;
	#endif

	kernel_thread->tid = 0;
	#if _MCCA == 0x8632
	kernel_thread->stack_size = 0x10000;
	kernel_thread->stack_lineaddr = kernel_stack;
	kernel_thread->stack_levladdr = kernel_stack;
	treat<uint32>(kernel_thread->stack_lineaddr) = 0xDEADBEEF;
	#elif _MCCA == 0x8664
	// x64 bootstrap stack is managed separately.
	#endif
	#if defined(_ARCH_ARM_ProfileM)
	extern byte _boot_stack[];
	kernel_thread->stack_size = 0x8000;
	kernel_thread->stack_lineaddr = _boot_stack;
	kernel_thread->stack_levladdr = (byte*)mempool.allocate(kernel_thread->stack_size, 15);
	*(stduint*)kernel_thread->stack_lineaddr = 0xDEADBEEF;
	*(stduint*)kernel_thread->stack_levladdr = 0xDEADBEEF;
	// The boot thread already runs on this PSP, only the handler MSP and the thread-mode EXC_RETURN are needed.
	kernel_thread->context.SP_svc = _IMM(kernel_thread->stack_levladdr) + kernel_thread->stack_size;
	kernel_thread->context.exc_return = 0xFFFFFFFD;
	#endif
	kernel_thread->processor_id = cpuid;
	kernel_thread->ring_coreid = cpuid; // Pin kernel thread to CPU 0
	current_thread(cpuid) = kernel_thread;
	#if _MCCA == 0x8664
	PCU_CORES_PERCORE[cpuid]->current_thread = kernel_thread;
	PCU_CORES_PERCORE[cpuid]->kernel_rsp = TRANSITION_STACK_TOP - cpuid * TRANSITION_STACK_SIZE;
	PCU_CORES_PERCORE[cpuid]->tss.RSP0 = PCU_CORES_PERCORE[cpuid]->kernel_rsp;
	#elif _MCCA == 0x8632
	if (PCU_CORES_PERCORE[cpuid]) {
		PCU_CORES_PERCORE[cpuid]->current_thread = kernel_thread;
		PCU_CORES_PERCORE[cpuid]->kernel_stack = _IMM(kernel_thread->stack_levladdr) + kernel_thread->stack_size - 0x10;
	}
	#endif
	//
	chain.Compare_f = ProcCmp;
	min_available_pid = 1;
	min_available_tid = 1;
	{
		auto files = kernel_task->fileman.Lock();
		files->cwd = Filesys::getRoot(); // Set kernel CWD
		files->cwd_inode = files->cwd ? files->cwd->d_inode : uni::SharedPtr<uni::vfs_inode>();
		files->root = Filesys::getRoot();
	}

	#if (_MCCA & 0xFF00) == 0x1000
	setMSCRATCH _IMM(&kernel_thread->context);
	setMIE(getMIE() | _MIE_MSIE);// software interrupts
	kernel_thread->context.kernel_sp = (usize)kernel_stack_top_cpu0;
	#endif
	kernel_thread->priority = 12;
	kernel_thread->time_slice = 4;
	kernel_thread->name.reset(StrHeap("kernel"));
	*kernel_task->focus_tty.Lock() = default_vtty;
	Taskman::AppendThread(kernel_thread);

	for0(cpu_i, PCU_CORES) {
		auto idle_task = Create((void*)Taskman::Idle, RING_M, false);
		if (!idle_task) continue;
		// Keep idle tasks outside the global pid/tid allocator so they do not
		// consume reserved Task_* ids. Use -1 as a sentinel identity so logs do
		// not confuse idle with the kernel thread (tid 0).
		idle_task->pid = ~_IMM0;
		idle_task->main_thread->tid = ~_IMM0;
		idle_task->main_thread->priority = 12; // lowest priority
		idle_task->main_thread->time_slice = 1;
		idle_task->main_thread->processor_id = cpu_i;
		idle_thread(cpu_i) = idle_task->main_thread;
		#if (_MCCA & 0xFF00) == 0x8600
		PCU_CORES_PERCORE[cpu_i]->idle_thread = idle_task->main_thread;
		#endif
	}
	#if CONFIG_DEBUG_CPUSUSAGE
	Sysinfo::RecordCpuCoreOnline(cpuid, current_thread(cpuid) == idle_thread(cpuid));
	#endif
}


bool _Taskman_Relocate_PIE(BlockTrait* source, const ELF_Header_t& header,
	stduint load_bias, ProcessBlock* pb, bool mapping_lock_held,
	byte* block_buffer);



ProcessBlock* Taskman::Create(void* entry, byte ring, bool append)
{
	auto ppb = AllocateTask();
	if (!ppb) return nullptr;
	ppb->ring = ring;
	ppb->parent_id = Task_Kernel;
	*ppb->focus_tty.Lock() = nullptr;
	{
		auto files = ppb->fileman.Lock();
		files->cwd = Filesys::getRoot(); // Default to root
		files->cwd_inode = files->cwd ? files->cwd->d_inode : uni::SharedPtr<uni::vfs_inode>();
		files->root = Filesys::getRoot();
	}
	
	auto tb = AllocateThread();
	if (!tb) {
		ProcessBlock::Release(ppb);
		return nullptr;
	}
	ppb->main_thread = tb;
	ppb->thread_list_head = tb;
	tb->parent_process = ppb;
	
	#if (_MCCA & 0xFF00) == 0x8600
	ppb->paging.root_level_page = (PageEntry *)getCR3();
	auto& new_ctx = tb->context;
	new_ctx.IP = _IMM(entry);
	new_ctx.CR3 = getCR3();
	new_ctx.RING = ring;
	SetSegment(&new_ctx);
	#if (_MCCA & 0xFF00) == 0x8600
	// Initialize FPU/SSE context to a safe state (masked exceptions)
	// Offset 0: FPU Control Word (0x037F = Mask all exceptions)
	treat<uint16>(&new_ctx.floating_point_context[0]) = 0x037F;
	// Offset 24: MXCSR (0x1F80 = Mask all SSE exceptions)
	treat<uint32>(&new_ctx.floating_point_context[24]) = 0x1F80;
	#endif
	tb->stack_size = DEFAULT_STACK_SIZE;
	tb->stack_lineaddr = (byte*)mempool.allocate(tb->stack_size, 12);
	tb->stack_levladdr = ring != RING_M ? (byte*)mempool.allocate(tb->stack_size, 12) : tb->stack_lineaddr;
	// [DIAG] Write stack canary at the bottom of the stack
	*(stduint*)tb->stack_lineaddr = 0xDEADBEEF;
	if (ring != RING_M && tb->stack_levladdr != tb->stack_lineaddr)
		*(stduint*)tb->stack_levladdr = 0xDEADBEEF;
	const stduint stack_top = _IMM(tb->stack_lineaddr) + DEFAULT_STACK_SIZE;
	new_ctx.SP = (stack_top & ~0xFlu) - 0x10 - sizeof(stduint);

	#elif (_MCCA & 0xFF00) == 0x1000
	tb->stack_size = DEFAULT_STACK_SIZE;
	tb->stack_levladdr = (byte*)mempool.allocate(tb->stack_size, PAGESIZE_4KB);
	auto& ctx = tb->context;
	ctx.sp = (stduint)mempool.allocate(DEFAULT_STACK_SIZE, 12) + DEFAULT_STACK_SIZE - 0x10;
	ctx.IP = _IMM(entry);
	ctx.mstatus = (ring << 11) | _MSTATUS_MPIE;
	ctx.kernel_sp = _IMM(tb->stack_levladdr) + tb->stack_size - 0x10;

	if (ring == RING_U) {
		_TODO// Paging
	}

	#elif defined(_ARCH_ARM_ProfileM) // All 32 bits
	tb->stack_size = DEFAULT_STACK_SIZE * 2;// the FAT/FileSys chain bottoms out 16KB, see the canary check
	tb->stack_lineaddr = (byte*)mempool.allocate(tb->stack_size, ring != RING_M ? 15 : 12);// a user stack is its own MPU region, 32KB aligned
	tb->stack_levladdr = (byte*)mempool.allocate(tb->stack_size, 15);// handler stack, kept off the user stack
	*(stduint*)tb->stack_lineaddr = 0xDEADBEEF;// stack canary
	*(stduint*)tb->stack_levladdr = 0xDEADBEEF;// handler stack canary
	auto& ctx = tb->context;
	// The first exception return pops this frame from PSP, see stm32h743.S
	stduint* frame = (stduint*)((_IMM(tb->stack_lineaddr) + tb->stack_size - 0x20) & ~_IMM(7));
	frame[0] = frame[1] = frame[2] = frame[3] = frame[4] = frame[5] = 0;// R0-R3, R12, LR
	frame[6] = _IMM(entry);// PC
	frame[7] = 0x01000000;// xPSR: T bit set
	ctx.sp = _IMM(frame);
	ctx.exc_return = 0xFFFFFFFD;// thread mode using PSP
	ctx.SP_svc = _IMM(tb->stack_levladdr) + tb->stack_size;// this task's MSP, see stm32h743.S
	ctx.CONTROL = (ring == RING_U) ? 1 : 0;// nPRIV

	#elif defined(_ARCH_ARM_ProfileA) && __BITS__ == 32
	tb->stack_size = DEFAULT_STACK_SIZE;
	// A user stack owns whole pages; its SVC stack remains privileged.
	tb->stack_lineaddr = (byte*)mempool.allocate(tb->stack_size,
		ring == RING_U ? PAGESIZE_4KB : 3);
	tb->stack_levladdr = (byte*)mempool.allocate(tb->stack_size, 3);
	auto discard = [&]() -> ProcessBlock* {
		if (tb->stack_lineaddr && tb->stack_lineaddr != (byte*)~_IMM0)
			mempool.deallocate(tb->stack_lineaddr, tb->stack_size);
		if (tb->stack_levladdr && tb->stack_levladdr != (byte*)~_IMM0)
			mempool.deallocate(tb->stack_levladdr, tb->stack_size);
		tb->~ThreadBlock();
		mempool.deallocate(tb, sizeof(ThreadBlock));
		ppb->main_thread = nullptr;
		ppb->thread_list_head = nullptr;
		ProcessBlock::Release(ppb);
		return nullptr;
	};
	if (!tb->stack_lineaddr || tb->stack_lineaddr == (byte*)~_IMM0 ||
		!tb->stack_levladdr || tb->stack_levladdr == (byte*)~_IMM0)
		return discard();
	if (ring == RING_U) MemSet(tb->stack_lineaddr, 0, tb->stack_size);
	*(stduint*)tb->stack_lineaddr = 0xDEADBEEF;
	*(stduint*)tb->stack_levladdr = 0xDEADBEEF;
	#if CONFIG_ENABLE_MMU
	if (ring == RING_U) {
		stduint ttbcr;
		__get_CP(15, 0, ttbcr, 2, 0, 2);
		// This bootstrap clone uses the full 4096-entry short-descriptor TTBR0 table.
		if (ttbcr != 0) return discard();
		// Own both table levels so permission changes and destruction cannot alter kernel tables.
		ppb->paging.Reset();
		if (!ppb->paging.root_level_page || !kernel_paging.root_level_page)
			return discard();
		stduint ctr;
		// ARM ARM DDI 0406C: CTR.DminLine gives the cache-line size in words.
		__get_CP(15, 0, ctr, 0, 0, 1);
		const stduint line_size = stduint(4) << ((ctr >> 16) & 15u);
		for (stduint index = 0; index < 4096; index++) {
			PageEntry inherited = kernel_paging.root_level_page[index];
			if (inherited.isTable(1)) {
				auto* table = (PageEntry*)mempool.allocate(0x1000, PAGESIZE_4KB);
				if (!table) return discard();
				MemCopyN(table, (void*)inherited.getAddress(1), 0x400);
				// A coarse L2 table has 256 descriptors; preserve its parent's attributes.
				inherited.l1p_table_entry.address = _IMM(table) >> 10;
				for (stduint offset = 0; offset < 0x400; offset += line_size)
					__set_DCCMVAC(uint32(_IMM(table) + offset));
			}
			ppb->paging.root_level_page[index] = inherited;
		}
		const stduint user_stack = _IMM(tb->stack_lineaddr);
		if (!ppb->paging.Map(user_stack, user_stack, tb->stack_size, PAGESIZE_4KB,
			PGPROP_present | PGPROP_writable | PGPROP_user_access |
			PGPROP_nonexecutable | PGTYPE_writeback)) return discard();
		// DCCMVAC publishes copied descriptors; DSB completes the cleans before a TTBR switch.
		for (stduint offset = 0; offset < 0x4000; offset += line_size)
			__set_DCCMVAC(uint32(_IMM(ppb->paging.root_level_page) + offset));
		__DSB();
	}
	else ppb->paging.root_level_page = kernel_paging.root_level_page;
	#endif
	auto& ctx = tb->context;
	ctx = {};
	const stduint entry_value = _IMM(entry);
	ctx.pc = entry_value & ~stduint(1);
	ctx.lr = entry_value;
	ctx.sp = (_IMM(tb->stack_lineaddr) + tb->stack_size) & ~stduint(7);
	ctx.SP_svc = (_IMM(tb->stack_levladdr) + tb->stack_size) & ~stduint(7);
	// Preserve the creator's asynchronous-abort mask instead of unmasking it on first entry.
	stduint creator_cpsr;
	_ASM volatile("mrs %0, cpsr" : "=r"(creator_cpsr));
	ctx.CPSR = (ring & 0x1Fu) | (1u << 6) | (creator_cpsr & (1u << 8)) |
		((entry_value & 1u) ? (1u << 5) : 0u);
	_ASM volatile("mrc p15, 0, %0, c2, c0, 0" : "=r"(ctx.TTBR0));
	_ASM volatile("mrc p15, 0, %0, c2, c0, 1" : "=r"(ctx.TTBR1));
	_ASM volatile("mrc p15, 0, %0, c2, c0, 2" : "=r"(ctx.TTBCR));
	_ASM volatile("mrc p15, 0, %0, c3, c0, 0" : "=r"(ctx.DACR));
	_ASM volatile("mrc p15, 0, %0, c13, c0, 1" : "=r"(ctx.CONTEXTIDR));
	#if CONFIG_ENABLE_MMU
	if (ring == RING_U) {
		// ARM ARM DDI 0406C: preserve TTBR0's cacheability/shareability bits for the new root.
		ctx.TTBR0 = _IMM(ppb->paging.root_level_page) | (ctx.TTBR0 & 0x7Bu);
	}
	#endif
	ctx.FPEXC = 0x40000000u;

	#endif

	tb->priority = (ring == RING_U) ? 3 : 0;
	tb->time_slice = (ring == RING_U) ? 3 : 4;
	
	if (append) {
		Append(ppb);
		AppendThread(tb);
	}
	return ppb;
}


#if CONFIG_ENABLE_MMU
//
ProcessBlock* Taskman::CreateFork(ProcessBlock* fo, const CallgateFrame* frame) {
	ProcessBlock* pb = Taskman::AllocateTask();
	if (!pb) return 0;
	
	ThreadBlock* target_fo_thread = fo->main_thread; // Fork clones main thread context for now

	auto ring = fo->ring;
	pb->ring = ring;
	pb->parent_id = fo->getID();
	Userman::InheritCredentials(*pb, *fo);
	{
		auto src_focus_tty = fo->focus_tty.Lock();
		*pb->focus_tty.Lock() = *src_focus_tty;
	}
	{
		auto src_files = fo->fileman.Lock();
		auto dst_files = pb->fileman.Lock();
		dst_files->cwd = src_files->cwd;
		dst_files->cwd_inode = src_files->cwd_inode;
		dst_files->cwd_identity = src_files->cwd_identity;
		dst_files->root = src_files->root;
	}
	auto tb = AllocateThread();
	if (!tb) {
		ProcessBlock::Release(pb);
		return nullptr;
	}
	pb->main_thread = tb;
	pb->thread_list_head = tb;
	tb->parent_process = pb;

	#if _MCCA == 0x8632 || _MCCA == 0x8664
	MutexLocal mapping_guard(&fo->mutex_mapping);
	// check undone and duplicate operations
	// 1. Context
	// 2. Copy segmants and stack
	// 3. FS Operation

	// ---- Stack ---- //
	tb->stack_size = target_fo_thread->stack_size;
	auto stack_norm = (byte*)mempool.allocate(tb->stack_size, 12);
	auto stack_ring = ring ? (byte*)mempool.allocate(tb->stack_size, 12) : stack_norm;
	struct ForkCowParentPage {
		stduint address;
		stduint physical_address;
		stduint writable_properties;
		bool operator==(const ForkCowParentPage& other) const {
			return address == other.address &&
				physical_address == other.physical_address &&
				writable_properties == other.writable_properties;
		}
	};
	uni::Vector<ForkCowParentPage> cow_parent_pages;
	bool child_vmas_owned = false;
	auto discard_child = [&]() -> ProcessBlock* {
		stduint file_count;
		{
			auto files = pb->fileman.Lock();
			file_count = files->pfiles.Count();
		}
		for (stduint fd = 0; fd < file_count; ++fd) pb->Close(fd);
		uni::UnpinExecutableImage(pb);
		for (stduint i = 0; i < cow_parent_pages.Count(); i++) {
			const auto& cow_page = cow_parent_pages[i];
			bool restored = false;
			MutexLocal file_guard(&uni::vfs_lock);
			{
				SpinlockLocal guard(&fo->vma_lock);
				pageint page = cow_page.address;
				PageEntry* entry = fo->paging.getEntry(page);
				stduint properties;
				if (_IMM(entry) != ~_IMM0 &&
					entry->DecodeLeafProperties(page.crt_level, properties) &&
					_IMM(fo->paging[cow_page.address]) == cow_page.physical_address &&
					properties == (cow_page.writable_properties & ~PGPROP_writable)) {
					PageEntry replacement;
					if (replacement.SetupAsLeaf(cow_page.physical_address,
						page.crt_level, cow_page.writable_properties)) {
						entry->raw = replacement.raw;
						restored = true;
					}
				}
			}
			if (restored) Memory::InvalidateProcessPage(fo, cow_page.address);
		}
		if (child_vmas_owned) {
			if (!pb->ReleaseAllVmas())
				plogerro("Failed to release fork child VMAs");
			pb->ReleaseLoadslices();
		}
		if (stack_ring && stack_ring != stack_norm && stack_ring != (byte*)~_IMM0)
			mempool.deallocate(stack_ring, tb->stack_size);
		if (stack_norm && stack_norm != (byte*)~_IMM0)
			mempool.deallocate(stack_norm, tb->stack_size);
		tb->~ThreadBlock();
		mempool.deallocate(tb, sizeof(ThreadBlock));
		pb->main_thread = nullptr;
		pb->thread_list_head = nullptr;
		ProcessBlock::Release(pb);
		return nullptr;
	};
	if (!stack_norm || stack_norm == (byte*)~_IMM0 ||
		!stack_ring || stack_ring == (byte*)~_IMM0) return discard_child();
	tb->stack_lineaddr = target_fo_thread->stack_lineaddr;
	tb->stack_levladdr = stack_ring;
	// [DIAG] Write stack canary at the bottom of the kernel stack
	*(stduint*)stack_ring = 0xDEADBEEF;

	// ---- Copy CR3 Mapping ---- //
	// - Segments Mapping with coping
	// - Kernel-Area Mapping
	// - Heap Area Mapping
	tb->context = target_fo_thread->context;
	//{TEMP} use simple method
	tb->context.CR3 = Taskman::CreatePaging(pb, ring, _IMM(stack_norm));
	if (!tb->context.CR3) return discard_child();

	// Copy Heap VMAs and mapped pages
	pb->heapbtm = fo->heapbtm;
	pb->heaptop = fo->heaptop;
	// Copy current protection and its mapping-time ceiling before cloning backing-file references.
	pb->vmas = fo->vmas;
	for (stduint i = 0; i < pb->vmas.Count(); i++) {
		if (pb->vmas[i].vm_type == VirtualMemoryAreaType::File)
			pb->vmas[i].vfile = nullptr;
	}
	if (pb->vmas.Count() != fo->vmas.Count()) return discard_child();
	// Inherit device mappings with their decoded memory type and register each contiguous run.
	for (stduint i = 0; i < pb->vmas.Count(); i++) {
		const auto& vma = pb->vmas[i];
		if (vma.vm_type != VirtualMemoryAreaType::Device) continue;
		for (stduint addr = vma.vm_start; addr < vma.vm_end;) {
			void* parent_phy = fo->paging[addr];
			if (parent_phy == (void*)~_IMM0) {
				addr += PAGE_SIZE;
				continue;
			}
			pageint page = addr;
			PageEntry* entry = fo->paging.getEntry(page);
			stduint properties;
			bool valid = _IMM(entry) != ~_IMM0 &&
				entry->DecodeLeafProperties(page.crt_level, properties) &&
				(properties & PGPROP_MASK_TYPE) != PGTYPE_default;
			stduint end = addr + PAGE_SIZE;
			while (valid && end < vma.vm_end) {
				void* next_phy = fo->paging[end];
				if (_IMM(next_phy) != _IMM(parent_phy) + end - addr) break;
				pageint next_page = end;
				PageEntry* next_entry = fo->paging.getEntry(next_page);
				stduint next_properties;
				if (_IMM(next_entry) == ~_IMM0 ||
					!next_entry->DecodeLeafProperties(next_page.crt_level,
						next_properties) || next_properties != properties) break;
				end += PAGE_SIZE;
			}
			if (!valid || !Memory::MapPages(pb->paging, addr,
				_IMM(parent_phy), end - addr, PAGESIZE_ANY, properties)) {
				plogerro("[PAGING] Failed to inherit device mapping during fork at VA=%[x]", addr);
				return discard_child();
			}
			addr = end;
		}
	}
	for (stduint i = 0; i < pb->vmas.Count(); i++) {
		auto& vma = pb->vmas[i];
		const auto& source_vma = fo->vmas[i];
		if (source_vma.vm_type == VirtualMemoryAreaType::File &&
			source_vma.vfile) {
			uni::vfs_file* nvfile = new uni::vfs_file(*(source_vma.vfile));
			if (!nvfile) {
				child_vmas_owned = true;
				return discard_child();
			}
			vma.vfile = nvfile;
		}
	}
	child_vmas_owned = true;
	auto inherit_file_pages = [&]() -> bool {
		MutexLocal copy_guard(&uni::shared_file_copy_lock);
		MutexLocal file_guard(&uni::vfs_lock);
		for (stduint i = 0; i < pb->vmas.Count(); ++i) {
			const auto& vma = pb->vmas[i];
			if (vma.vm_type != VirtualMemoryAreaType::File || !vma.vfile) continue;
			uni::UniquePtr<uni::Vector<uni::VFSFileMapping>> prepared;
			if (!uni::PrepareFileMapping(vma.vfile->f_inode.get(),
				uni::VFSFileMapping { pb, vma.vm_start, vma.vm_end, vma.file_offset }, prepared)) return false;
			uni::CommitFileMapping(vma.vfile->f_inode.get(), prepared);
		}
		for (stduint i = 0; i < fo->vmas.Count(); i++) {
			const auto& vma = fo->vmas[i];
			for (stduint addr = vma.vm_start; addr < vma.vm_end; addr += 0x1000) {
				void* parent_phy = (void*)~_IMM0;
				stduint parent_properties = 0;
				{
					SpinlockLocal guard(&fo->vma_lock);
					parent_phy = fo->paging[addr];
					if (parent_phy != (void*)~_IMM0) {
						pageint page = addr;
						PageEntry* entry = fo->paging.getEntry(page);
						if (_IMM(entry) == ~_IMM0 ||
							!entry->DecodeLeafProperties(page.crt_level,
								parent_properties)) parent_phy = (void*)~_IMM0;
					}
				}
				if (parent_phy != (void*)~_IMM0) {
					if (vma.vm_type == VirtualMemoryAreaType::Device) continue;
					ManagedPageSource source = vma.vm_type == VirtualMemoryAreaType::File ?
						ManagedPageSource::File : ManagedPageSource::Anonymous;
					const bool cow_page =
						(vma.vm_type == VirtualMemoryAreaType::Anonymous ||
							vma.vm_type == VirtualMemoryAreaType::File) &&
						vma.vm_mode == VirtualMemoryAreaMode::Private &&
						(vma.vm_flags & PGPROP_writable);
					const bool shared_file_page =
						vma.vm_type == VirtualMemoryAreaType::File &&
						vma.vm_mode == VirtualMemoryAreaMode::Shared;
					#if _MCCA != 0x8632 && _SYS_MULTICORE
					if (shared_file_page && (parent_properties & PGPROP_writable) &&
						Taskman::PCU_CORES > 1) return false;
					#endif
					const bool protect_parent = cow_page || shared_file_page;
					if (!(vma.vm_flags & PGPROP_writable) || protect_parent) {
						if (!Memory::RetainManagedPageMapping(_IMM(parent_phy))) {
							plogerro("Failed to retain shared VMA page during fork at VA=%[x]",
								addr);
							return false;
						}
						stduint child_properties = parent_properties;
						if (protect_parent) child_properties &= ~PGPROP_writable;
						if (protect_parent && (parent_properties & PGPROP_writable)) {
							if (!cow_parent_pages.Append({ addr, _IMM(parent_phy), parent_properties })) {
								Memory::ReleaseManagedPageMapping(_IMM(parent_phy));
								return false;
							}
							bool downgraded = false;
							{
								SpinlockLocal guard(&fo->vma_lock);
								pageint page = addr;
								PageEntry* entry = fo->paging.getEntry(page);
								stduint current_properties;
								if (_IMM(entry) != ~_IMM0 &&
									entry->DecodeLeafProperties(page.crt_level,
										current_properties) &&
									_IMM(fo->paging[addr]) == _IMM(parent_phy) &&
									current_properties == parent_properties) {
									PageEntry replacement;
									if (replacement.SetupAsLeaf(_IMM(parent_phy),
										page.crt_level, child_properties)) {
										entry->raw = replacement.raw;
										downgraded = true;
									}
								}
							}
							if (!downgraded) {
								cow_parent_pages.Remove(cow_parent_pages.Count() - 1);
								Memory::ReleaseManagedPageMapping(_IMM(parent_phy));
								plogerro("Failed to protect COW parent page during fork at VA=%[x]",
									addr);
								return false;
							}
							Memory::InvalidateProcessPage(fo, addr);
							uni::WaitForFileUserCopies();
						}
						if (!pb->paging.Map(addr, _IMM(parent_phy), PAGE_SIZE,
							PAGESIZE_4KB, child_properties)) {
							Memory::ReleaseManagedPageMapping(_IMM(parent_phy));
							plogerro("Failed to share VMA page during fork at VA=%[x]",
								addr);
							return false;
						}
						if (shared_file_page &&
							!uni::RegisterSharedFileAlias(vma.vfile->f_inode.get(),
								vma.file_offset + addr - vma.vm_start, pb, addr,
								_IMM(parent_phy))) {
							pb->paging.Unmap(addr, PAGE_SIZE);
							Memory::ReleaseManagedPageMapping(_IMM(parent_phy));
							return false;
						}
						ManagedPageInfo page_info;
						// A private file VMA may already hold an anonymous COW page.
					KASSERT(Memory::QueryManagedPage(_IMM(parent_phy), page_info) &&
							(page_info.source == source ||
								(cow_page && vma.vm_type == VirtualMemoryAreaType::File &&
									page_info.source == ManagedPageSource::Anonymous)) &&
							page_info.mapping_refs >= 2);
						if (cow_page) {
							bool cow_mapping_valid;
							{
								SpinlockLocal guard(&fo->vma_lock);
								pageint parent_page = addr;
								pageint child_page = addr;
								PageEntry* parent_entry = fo->paging.getEntry(parent_page);
								PageEntry* child_entry = pb->paging.getEntry(child_page);
								stduint current_parent_properties;
								stduint current_child_properties;
								cow_mapping_valid = _IMM(fo->paging[addr]) == _IMM(parent_phy) &&
									_IMM(pb->paging[addr]) == _IMM(parent_phy) &&
									_IMM(parent_entry) != ~_IMM0 &&
									_IMM(child_entry) != ~_IMM0 &&
									parent_entry->DecodeLeafProperties(parent_page.crt_level,
										current_parent_properties) &&
									child_entry->DecodeLeafProperties(child_page.crt_level,
										current_child_properties) &&
									!(current_parent_properties & PGPROP_writable) &&
									!(current_child_properties & PGPROP_writable);
							}
							KASSERT(cow_mapping_valid);
						}
						continue;
					}
					stduint properties = vma.vm_flags & (PGPROP_present |
						PGPROP_writable | PGPROP_user_access | PGPROP_nonexecutable);
					void* child_phy = mempool.allocate(0x1000, 12);
					if (!child_phy || child_phy == (void*)~_IMM0) {
						plogerro("Failed to allocate VMA page during fork at VA=%[x]", addr);
						return false;
					}
					MemSet((void*)(child_phy), 0, 0x1000); // Zero-fill child page
					MemCopyP((void*)(child_phy), kernel_paging, (const void*)(parent_phy), kernel_paging, 0x1000);
					if (!Memory::AdoptManagedPage(_IMM(child_phy), source))
						return false;
					if (!pb->paging.Map(addr, _IMM(child_phy), PAGE_SIZE,
						PAGESIZE_4KB, properties)) {
						Memory::ReleaseManagedPageMapping(_IMM(child_phy));
						plogerro("Failed to map copied VMA page during fork at VA=%[x]", addr);
						return false;
					}
				}
			}
		}
		return true;
	};
	if (!inherit_file_pages()) return discard_child();
	for0a(i, fo->load_slices) {
		if (!fo->load_slices[i].length) break;
		pb->load_slices[i] = fo->load_slices[i];
		stduint appendix = fo->load_slices[i].address & _IMM(PAGE_SIZE - 1);
		stduint pagesize = vaultAlignHexpow(PAGE_SIZE, fo->load_slices[i].length + appendix);
		stduint mapsrc = fo->load_slices[i].address & ~_IMM(PAGE_SIZE - 1);
		for (stduint vaddr = mapsrc; vaddr < mapsrc + pagesize; vaddr += PAGE_SIZE) {
			void* parent_phy = fo->paging[vaddr];
			if (parent_phy != (void*)~_IMM0 && pb->paging[vaddr] == (void*)~_IMM0) {
				void* child_phy = mempool.allocate(PAGE_SIZE, 12);
				if (!child_phy || child_phy == (void*)~_IMM0)
					return discard_child();
				if (!Memory::AdoptManagedPage(_IMM(child_phy),
					ManagedPageSource::ELF)) return discard_child();
				if (!pb->paging.Map(vaddr, (stduint)child_phy, PAGE_SIZE,
					PAGESIZE_4KB, _TEMP PGPROP_present | PGPROP_writable |
					PGPROP_user_access)) {
					Memory::ReleaseManagedPageMapping(_IMM(child_phy));
					return discard_child();
				}
				// ploginfo("memcpyp: %x+%x, ., %x, ., %x", mapsrc, appendix, fo->load_slices[i].address, fo->load_slices[i].length);
				MemCopyP((void*)vaddr, pb->paging, (void*)vaddr, fo->paging, PAGE_SIZE);
			}
		}
	}

	tb->priority = target_fo_thread->priority;
	tb->time_slice = target_fo_thread->time_slice;

	// ---- Stack and Gen.Regis ---- //
	const stduint stack_loc_top = _IMM(tb->stack_lineaddr) + tb->stack_size;
	const stduint stack_lev_top = _TEMP 0x1000 + tb->stack_size * 2;
	//
	tb->context.ES = SegDaR3 | ring;
	tb->context.CS = getCS(ring);
	tb->context.SS = getSS(ring);
	tb->context.DS = tb->context.ES;
	tb->context.FS = tb->context.ES;
	tb->context.GS = tb->context.ES;
	
	MemCopyP(tb->stack_lineaddr, pb->paging, target_fo_thread->stack_lineaddr, fo->paging, tb->stack_size);

	tb->context.AX = nil; // return from fork()
	tb->context.CX = frame->cx;
	tb->context.DX = frame->dx;
	tb->context.BX = frame->bx;
	tb->context.SI = frame->si;
	tb->context.DI = frame->di;
	tb->context.BP = frame->bp;
	tb->context.IP = frame->ip;
	ploginfo("[fork] parent=%u child_pending sp0=%[x] stack=[%[x],%[x]) ip=%[x]",
		fo->getID(), frame->sp0, tb->stack_lineaddr,
		_IMM(tb->stack_lineaddr) + tb->stack_size, frame->ip);
	tb->context.SP = frame->sp0;
	#if _MCCA == 0x8664
	tb->context.GPR[8] = frame->r8;
	tb->context.GPR[9] = frame->r9;
	tb->context.GPR[10] = frame->r10;
	tb->context.GPR[11] = frame->r11;
	tb->context.GPR[12] = frame->r12;
	tb->context.GPR[13] = frame->r13;
	tb->context.GPR[14] = frame->r14;
	tb->context.GPR[15] = frame->r15;
	#endif
	(tb->context.FLAG) |= 0x200;// IF

	// ---- File ---- //
	bool descriptors_ready = true;
	{
		auto src_files = fo->fileman.Lock();
		auto dst_files = pb->fileman.Lock();
		dst_files->pfiles.Clear();
		for (stduint i = 0; i < src_files->pfiles.Count(); i++) {
			if (src_files->pfiles[i]) {
				auto* clone = FileDescriptor_Clone(src_files->pfiles[i]);
				if (!clone) { descriptors_ready = false; break; }
				dst_files->pfiles.Append(clone);
			} else {
				dst_files->pfiles.Append(nullptr);
			}
		}
	}

	if (!descriptors_ready) return discard_child();
	if (!uni::CloneExecutableImagePin(fo, pb)) return discard_child();
	// Taskman::DumpTask(pb);
	Taskman::Append(pb);
	Taskman::AppendThread(tb);

	auto pb_focus_tty = pb->focus_tty.Lock();
	if (*pb_focus_tty && (*pb_focus_tty)->type) {
		auto pblock = (vtty_type_t*)(*pb_focus_tty)->type;
		pblock->proc_group.Append(pb->pid);
	}
	return pb;

	#else
	return nullptr;
	#endif
}

#endif

namespace uni { extern Mutex vfs_lock; }// the VFS serializes file I/O on this lock; the loader shares it to keep the FAT buffers private per reader
#if CONFIG_ENABLE_MMU
namespace uni {
	bool TransferExecutableImagePin(ProcessBlock* source,
		ProcessBlock* destination);
}
#endif

ProcessBlock* Taskman_CreateELF_File(BlockTrait* source,
	uni::vfs_file* image_file, byte ring, const ProcessCredentials& credentials, ELFLoadInfo* info);

// File reads release vfs_lock before the ELF loader acquires other locks.
class LockedFileBlockBridge : public FileBlockBridge {
public:
	using FileBlockBridge::FileBlockBridge;
	using FileBlockBridge::Read;
	bool Read(stduint block, void* destination, stduint times = 1) override {
		MutexLocal guard(&uni::vfs_lock);
		return FileBlockBridge::Read(block, destination, times);
	}
};

// Authorize before loading on MMU and noMMU, and retain the opened inode until all image reads finish.
static ProcessBlock* LoadProgramFile(const char* path, byte ring,
	const ProcessCredentials& credentials, vfs_dentry* cwd, uint64 cwd_identity, ELFLoadInfo* info) {
	vfs_file* opened = nullptr;
	ELFLoadInfo local_info{};
	if (!info) info = &local_info;
	const int status = Filesys::OpenExecutable(path, &opened, credentials, cwd, cwd_identity,
		&info->credentials, &info->content_version);
	info->identity_change = info->credentials.efct.uid != credentials.efct.uid || info->credentials.efct.gid != credentials.efct.gid;
	if (status) {
		plogwarn("[exec] authorization failed path=%s uid=%u gid=%u error=%d", path, credentials.efct.uid, credentials.efct.gid, status);
		return nullptr;
	}
	ProcessBlock* task;
	{
		auto inode = opened->f_inode;
		FilesysTrait* fs;
		void* handler;
		stduint size;
		{
			MutexLocal guard(&vfs_lock);
			fs = inode->mount_state->filesystem;
			handler = inode->internal_handler;
			size = inode->i_size;
		}
		LockedFileBlockBridge source(fs, handler, size, 512);
		// Each read releases vfs_lock before the loader takes mapping, allocation, or scheduler locks.
		task = Taskman_CreateELF_File(&source, opened, ring, credentials, info);
	}
	Filesys::Close(opened);
	return task;
}

// Trusted boot and driver loaders explicitly authorize with root credentials before publishing the task.
ProcessBlock* Taskman::CreateFile(const char* path, byte ring, stduint parent, vfs_dentry* base, bool append) {
	const ProcessCredentials credentials{};
	uint64 cwd_identity = 0;
	if (base) {
		// Trusted callers supply a live base; retain its identity for the subsequent checked lookup.
		MutexLocal guard(&vfs_lock);
		if (!base->d_inode) return nullptr;
		cwd_identity = base->d_inode->identity;
	}
	auto* task = LoadProgramFile(path, ring, credentials, base, cwd_identity, nullptr);
	if (!task) return nullptr;
	task->parent_id = parent;
	auto* pparent = ProcessBlock::AcquireActiveByPID(parent);
	if (pparent) {
		{
			auto parent_files = pparent->fileman.Lock();
			auto task_files = task->fileman.Lock();
			task_files->cwd = parent_files->cwd;
			task_files->cwd_inode = parent_files->cwd_inode;
			task_files->cwd_identity = parent_files->cwd_identity;
			task_files->root = parent_files->root;
		}
		ProcessBlock::Release(pparent);
	}
	if (append) {
		Taskman::Append(task);
		Taskman::AppendThread(task->main_thread);
	}
	printlog(_LOG_INFO, "Loaded %s", path);
	return task;
}

// The new image is not yet on the task or thread chain.
void Taskman::DiscardUnstartedProcess(ProcessBlock* process) {
	if (!process) return;
	process->InvalidateBindings();
	stduint file_count;
	{
		auto files = process->fileman.Lock();
		file_count = files->pfiles.Count();
	}
	for (stduint index = 0; index < file_count; ++index) process->Close(index);
	ThreadBlock* thread = process->main_thread;
	#if CONFIG_ENABLE_MMU
	void* user_stack = thread ?
		process->paging[_IMM(thread->stack_lineaddr) & ~_IMM(PAGE_SIZE - 1)] :
		(void*)~_IMM0;
	{
		MutexLocal mapping_guard(&process->mutex_mapping);
		process->ReleaseAllVmas();
		process->ReleaseLoadslices();
	}
	uni::UnpinExecutableImage(process);
	if (thread) {
		if (thread->stack_levladdr && thread->stack_levladdr != user_stack)
			mempool.deallocate(thread->stack_levladdr, thread->stack_size);
		if (user_stack != (void*)~_IMM0)
			mempool.deallocate(user_stack, thread->stack_size);
		thread->~ThreadBlock();
		mempool.deallocate(thread, sizeof(ThreadBlock));
		process->main_thread = nullptr;
		process->thread_list_head = nullptr;
	}
	#else
	process->ReleaseLoadslices();
	if (thread) {
		if (thread->stack_levladdr &&
			thread->stack_levladdr != thread->stack_lineaddr)
			mempool.deallocate(thread->stack_levladdr, thread->stack_size);
		if (thread->stack_lineaddr)
			mempool.deallocate(thread->stack_lineaddr, thread->stack_size);
		thread->~ThreadBlock();
		mempool.deallocate(thread, sizeof(ThreadBlock));
		process->main_thread = nullptr;
		process->thread_list_head = nullptr;
	}
	#endif
	ProcessBlock::Release(process);
}

//
ProcessBlock* Taskman::Exec(ProcessBlock* parent_pb, rostr usr_fullpath, char** usr_argv, char** usr_envp)
{
	static char buf_fullpath[_TEMP 512];
	const stduint parent = parent_pb ? parent_pb->pid : 0;
	if (!parent_pb || !MccaStrCopyP(buf_fullpath, sizeof(buf_fullpath),
		usr_fullpath, parent_pb) || !buf_fullpath[0]) return nullptr;
	ELFLoadInfo info{};
	vfs_dentry* parent_cwd;
	uint64 cwd_identity;
	{
		auto files = parent_pb->fileman.Lock();
		parent_cwd = files->cwd;
		cwd_identity = files->cwd_identity;
	}
	const auto context = Userman::GetCreationContext(*parent_pb);
	const auto& credentials = context.credentials;
	auto* new_pb = LoadProgramFile(buf_fullpath, RING_U, credentials,
		parent_cwd, cwd_identity, &info);
	if (!new_pb) return nullptr;
	Userman::InitializeCredentials(*new_pb, info.credentials);
	Userman::InitializeCreationMask(*new_pb, context.mask);
	new_pb->parent_id = parent;
	stduint new_sp = Taskman::SetupStack(new_pb, parent_pb, usr_argv, usr_envp,
		info.entry, info.phdr, info.phnum, info.phent);
	if (!new_sp) {
		DiscardUnstartedProcess(new_pb);
		return nullptr;
	}

	#if (_MCCA & 0xFF00) == 0x8600
	new_pb->main_thread->context.SP = new_sp;
	ploginfo("[exec] parent=%u new=%p entry=%[x] sp=%[x] stack=[%[x],%[x]) heap=[%[x],%[x]) path=%s",
		parent, new_pb, new_pb->main_thread->context.IP, new_sp,
		new_pb->main_thread->stack_lineaddr,
		_IMM(new_pb->main_thread->stack_lineaddr) + new_pb->main_thread->stack_size,
		new_pb->heapbtm, new_pb->heaptop, buf_fullpath);
	#if (_MCCA & 0xFF00) == 0x8600
	treat<uint16>(&new_pb->main_thread->context.floating_point_context[0]) = 0x037F;
	treat<uint32>(&new_pb->main_thread->context.floating_point_context[24]) = 0x1F80;
	#endif
	SetSegment(&new_pb->main_thread->context);
	#elif (_MCCA & 0xFF00) == 0x1000
	new_pb->main_thread->context.sp = new_sp;
	#elif defined(_ARCH_ARM_ProfileM)
	stduint* frame = (stduint*)(new_sp - 0x20);
	frame[0] = *(const stduint*)new_sp;
	frame[1] = new_sp + sizeof(stduint);
	frame[2] = new_sp + (frame[0] + 2) * sizeof(stduint);
	frame[3] = 0;
	frame[4] = 0;
	frame[5] = 0;
	frame[6] = info.entry | 1;
	frame[7] = 0x01000000;
	new_pb->main_thread->context.sp = _IMM(frame);
	#endif

	new_pb->main_thread->unsolved_msg = nullptr;
	new_pb->main_thread->block_reason = ThreadBlock::BlockReason::BR_None;

	{
		auto parent_files = parent_pb->fileman.Lock();
		auto new_files = new_pb->fileman.Lock();
		new_files->cwd = parent_files->cwd;
		new_files->cwd_inode = parent_files->cwd_inode;
		new_files->cwd_identity = parent_files->cwd_identity;
		new_files->root = parent_files->root;
	}
	{
		auto parent_focus_tty = parent_pb->focus_tty.Lock();
		*new_pb->focus_tty.Lock() = *parent_focus_tty;
	}

	#if !CONFIG_ENABLE_MMU
	bool standard_cloned[3] = {};
	bool standards_ready = true;
	{
		auto parent_files = parent_pb->fileman.Lock();
		auto new_files = new_pb->fileman.Lock();
		new_files->pfiles.Clear();
		for (stduint fd = 0; fd < numsof(standard_cloned); fd++) {
			FileDescriptor* clone = nullptr;
			if (fd < parent_files->pfiles.Count() && parent_files->pfiles[fd]) {
				clone = FileDescriptor_Clone(parent_files->pfiles[fd]);
				if (!clone) {
					standards_ready = false;
					break;
				}
				standard_cloned[fd] = true;
			}
			new_files->pfiles.Append(clone);
		}
	}
	if (!standards_ready) {
		for (stduint fd = 0; fd < numsof(standard_cloned); fd++) {
			if (standard_cloned[fd]) new_pb->Close(fd);
		}
		DiscardUnstartedProcess(new_pb);
		return nullptr;
	}
	#endif

	auto new_focus_tty = new_pb->focus_tty.Lock();
	#if CONFIG_ENABLE_MMU
	if (*new_focus_tty) {
		new_pb->Open("/dev/tty", O_RDWR); // stdin
		new_pb->Open("/dev/tty", O_RDWR); // stdout
		new_pb->Open("/dev/tty", O_RDWR); // stderr
	}
	#endif

	Taskman::Append(new_pb);
	Taskman::AppendThread(new_pb->main_thread);
	if (*new_focus_tty && (*new_focus_tty)->type) {
		auto pblock = (vtty_type_t*)(*new_focus_tty)->type;
		pblock->proc_group.Append(new_pb->pid);
	}
	return new_pb;
}

#if CONFIG_ENABLE_MMU

//
ProcessBlock* Taskman::Exet(ProcessBlock* current_pb, rostr usr_fullpath,
	char** usr_argv, char** usr_envp)
{
	static char buf_fullpath[512];

	if (!current_pb || !current_pb->main_thread) return nullptr;
	if (current_pb->thread_list_head != current_pb->main_thread ||
		current_pb->main_thread->process_thread_next) {
		plogerro("%s: multi-threaded exec is not supported", __FUNCIDEN__);
		return nullptr;
	}
	if (!MccaStrCopyP(buf_fullpath, sizeof(buf_fullpath),
		usr_fullpath, current_pb) || !buf_fullpath[0]) return nullptr;
	ELFLoadInfo info;
	vfs_dentry* current_cwd;
	uint64 cwd_identity;
	{
		auto files = current_pb->fileman.Lock();
		current_cwd = files->cwd;
		cwd_identity = files->cwd_identity;
	}
	// Prepare using the current process credentials before entering the destructive image commit.
	const auto credentials = Userman::GetCredentials(*current_pb);
	auto* replacement = LoadProgramFile(buf_fullpath, current_pb->ring,
		credentials, current_cwd, cwd_identity, &info);
	if (!replacement) return nullptr;
	Userman::InitializeCredentials(*replacement, info.credentials);
	const stduint new_sp = Taskman::SetupStack(replacement, current_pb,
		usr_argv, usr_envp, info.entry, info.phdr, info.phnum, info.phent);
	if (!new_sp) {
		DiscardUnstartedProcess(replacement);
		return nullptr;
	}

	#if (_MCCA & 0xFF00) == 0x8600
	replacement->main_thread->context.SP = new_sp;
	#elif (_MCCA & 0xFF00) == 0x1000
	replacement->main_thread->context.sp = new_sp;
	#endif

	bool old_image_released = false;
	{
		MutexLocal mapping_guard(&current_pb->mutex_mapping);
		// The replacement is complete; this is the only destructive commit point.
		// Credentials are published only after the replacement image commits.
		bool mapping_storage_ready = true;
		{
			MutexLocal file_guard(&uni::vfs_lock);
			SpinlockLocal guard(&current_pb->vma_lock);
			const stduint original = current_pb->vmas.Count();
			while (current_pb->vmas.Count() < replacement->vmas.Count()) {
				if (!current_pb->vmas.Append(VirtualMemoryArea())) {
					mapping_storage_ready = false;
					break;
				}
			}
			if (current_pb->vmas.Count() > original)
				current_pb->vmas.Remove(original, current_pb->vmas.Count() - original);
		}
		if (mapping_storage_ready && current_pb->ReleaseAllVmas()) {
			current_pb->ReleaseLoadslices();

			{
				MutexLocal file_guard(&uni::vfs_lock);
				auto* old_root = current_pb->paging.root_level_page;
				current_pb->paging.root_level_page =
					replacement->paging.root_level_page;
				replacement->paging.root_level_page = old_root;
				{
					SpinlockLocal guard(&current_pb->vma_lock);
					current_pb->vmas = replacement->vmas;
				}
				uni::TransferFileMappings(replacement, current_pb);
				for (stduint i = 0; i < replacement->vmas.Count(); i++)
					replacement->vmas[i].vfile = nullptr;
				replacement->vmas.Clear();
				for0a(i, current_pb->load_slices) {
					current_pb->load_slices[i] = replacement->load_slices[i];
					replacement->load_slices[i].address = 0;
					replacement->load_slices[i].length = 0;
				}
				current_pb->heapbtm = replacement->heapbtm;
				current_pb->heaptop = replacement->heaptop;

				#if (_MCCA & 0xFF00) == 0x8600
				current_pb->main_thread->context.CR3 =
					replacement->main_thread->context.CR3;
				current_pb->main_thread->context.IP =
					replacement->main_thread->context.IP;
				current_pb->main_thread->context.SP = new_sp;
				current_pb->main_thread->context.AX = 0;
				current_pb->main_thread->context.CX = 0;
				treat<uint16>(&current_pb->main_thread->
					context.floating_point_context[0]) = 0x037F;
				treat<uint32>(&current_pb->main_thread->
					context.floating_point_context[24]) = 0x1F80;
				SetSegment(&current_pb->main_thread->context);
				#elif (_MCCA & 0xFF00) == 0x1000
				current_pb->main_thread->context.satp =
					replacement->main_thread->context.satp;
				current_pb->main_thread->context.IP =
					replacement->main_thread->context.IP;
				current_pb->main_thread->context.sp = new_sp;
				#endif
			}
			const bool pin_transferred =
				uni::TransferExecutableImagePin(replacement, current_pb);
			KASSERT(pin_transferred);
			Userman::CommitExecCredentials(*current_pb, info.credentials);
			old_image_released = true;
		}
	}
	if (!old_image_released) {
		DiscardUnstartedProcess(replacement);
		return nullptr;
	}
	DiscardUnstartedProcess(replacement);

	{
		extern Spinlock comm_lock;
		SpinlockLocal guard(&comm_lock);
		UnlinkWaitEntry(current_pb->main_thread);
		current_pb->main_thread->unsolved_msg = nullptr;
		current_pb->main_thread->recv_fo_whom = nullptr;
		current_pb->main_thread->queue_wait_queuenext = nullptr;
		current_pb->main_thread->send_to_whom = nullptr;
		current_pb->main_thread->queue_send_queuehead = nullptr;
		current_pb->main_thread->queue_send_queuenext = nullptr;
	}
	current_pb->main_thread->block_reason = ThreadBlock::BlockReason::BR_None;
	using TBS = ThreadBlock::State;
	if (current_pb->main_thread->state != TBS::Ready)
		current_pb->main_thread->state = TBS::Ready;
	Taskman::EnqueueReady(current_pb->main_thread);
	return current_pb;
}
#endif
