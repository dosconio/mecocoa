// ASCII g++ TAB4 LF
// AllAuthor: @dosconio, @ArinaMgk
// Copyright: Dosconio Mecocoa, BSD 3-Clause License
#include "../include/mecocoa.hpp"
#include "c/arith.h"
#include <c/API-POSIX/fcntl.h>
#include <c/msgface.h>
// for x86, one slice should begin with 0x100000 (above F000:FFFF)

#if CONFIG_ENABLE_MMU
namespace uni {
	extern Mutex vfs_lock;
	extern Mutex shared_file_copy_lock;
	extern Atomic<stduint> shared_file_copy_epoch;
	extern Atomic<stduint> shared_file_active_user_copies[2];
	bool UserBufferAccessibleWithoutFault(ProcessBlock* process, stduint address,
		size_t length, bool write);
	bool AcquireCachedFileMappingPage(vfs_inode* inode, uint64 file_offset,
		uint64& version, stduint& physical_address);
	void UnpinMappedExecutableImage(ProcessBlock* process, vfs_inode* inode);
	void* MapSharedFileVmaPage(ProcessBlock* process, stduint address,
		VirtualMemoryAccess access, stduint expected_flags, stduint expected_prot,
		uint64 file_offset, vfs_inode* inode, VmaFaultCause* cause);
	void* ResolveSharedFileWrite(ProcessBlock* process, stduint address);
	bool UnregisterSharedFileAlias(uint64 identity, uint64 file_offset,
		ProcessBlock* process, stduint address);
	bool FlushSharedFilePage(uint64 identity, uint64 file_offset);
	bool FlushSharedFilePageWithCopyLock(uint64 identity, uint64 file_offset);
}

static bool PageIsUserAccessible(ProcessBlock* pb, stduint address);
static bool RemoveInheritedKernelMapping(ProcessBlock* pb, stduint address);
#endif

stduint MccaMemCopyPPrepared(
	void* dest, ProcessBlock* pd, bool dker,
	const void* sors, ProcessBlock* ps, bool sker,
	size_t n) {
	#if CONFIG_ENABLE_MMU
	extern Paging kernel_paging;
	for (unsigned retry = 0; retry < 4; retry++) {
		if ((pd && !dker) || (ps && !sker)) {
			// Join an epoch, then recheck permissions after a possible downgrade.
			// A flush waits for copies counted in its previous epoch.
			const stduint epoch = uni::shared_file_copy_epoch.load(uni::MemoryOrder_Seq_Cst);
			auto& active = uni::shared_file_active_user_copies[epoch & 1];
			active.fetch_add(1, uni::MemoryOrder_Seq_Cst);
			if (uni::shared_file_copy_epoch.load(uni::MemoryOrder_Seq_Cst) != epoch) {
				active.fetch_sub(1, uni::MemoryOrder_Seq_Cst);
				continue;
			}
			if ((pd && !dker && !uni::UserBufferAccessibleWithoutFault(pd, (stduint)dest, n, true)) ||
				(ps && !sker && !uni::UserBufferAccessibleWithoutFault(ps, (stduint)sors, n, false))) {
				active.fetch_sub(1, uni::MemoryOrder_Seq_Cst);
				return 0;
			}
			const stduint copied = MemCopyP(dest, pd && !dker ? pd->paging : kernel_paging,
				sors, ps && !sker ? ps->paging : kernel_paging, n);
			active.fetch_sub(1, uni::MemoryOrder_Seq_Cst);
			return copied;
		}
		return MemCopyP(dest, kernel_paging, sors, kernel_paging, n);
	}
	return 0;
	#else
	return (MemCopyN(dest, sors, n), n);
	#endif
}

bool MccaStrCopyP(char* destination, stduint capacity,
	const char* source, ProcessBlock* process, stduint* length, stdsint* error) {
	if (error) *error = -EFAULT;
	if (length) *length = 0;
	if (destination && capacity) destination[0] = '\0';
	if (!capacity || !source || !process || (!destination && !length))
		return false;
	#if !CONFIG_ENABLE_MMU
	for (stduint copied = 0; copied < capacity; copied++) {
		if ((stduint)source > ~_IMM0 - copied) return false;
		const char value = source[copied];
		if (destination) destination[copied] = value;
		if (value) continue;
		if (length) *length = copied;
		if (error) *error = 0;
		return true;
	}
	#else
	const stduint base = (stduint)source;
	const bool source_in_kernel = process->ring == RING_M;
	for (stduint copied = 0; copied < capacity;) {
		if (base > ~_IMM0 - copied) return false;
		const stduint address = base + copied;
		stduint chunk = minof(capacity - copied,
			_IMM(PAGE_SIZE) - (address & (PAGE_SIZE - 1)));
		uint64 word = 0;
		if (!destination) chunk = minof(chunk, _IMM(sizeof(word)));
		char* target = destination ? destination + copied : (char*)&word;
		if (MccaMemCopyP(target, nullptr, true,
			(const void*)address, source_in_kernel ? nullptr : process,
			source_in_kernel, chunk) != chunk) {
			if (destination) destination[0] = '\0';
			return false;
		}
		for (stduint i = 0; i < chunk; i++) {
			if (target[i]) continue;
			if (length) *length = copied + i;
			if (error) *error = 0;
			return true;
		}
		copied += chunk;
	}
	#endif
	if (destination) destination[0] = '\0';
	if (error) *error = -ENAMETOOLONG;
	return false;
}

_ESYM_C Handler_t FILE_ENTO, FILE_ENDO;

Memory mem;
stduint Memory::total_memsize = 0;
bool map_ready = false;


Mempool mempool0 = {};
LockedAllocator mempool(&mempool0);

#if 0 // for small flash board
#define mempool (*pmempool)
#endif

// - Memory::clear_bss
void Memory::clear_bss() {
	MemSet(&BSS_ENTO, &BSS_ENDO - &BSS_ENTO, 0);
}



// ---- x86 ----
#ifdef _ARC_x86 // x86:
Letvar(Memory::p_basic, byte*, 0x1000); //.. 0x7000
Letvar(Memory::p_ext, byte*, mem_area_exten_beg);
stduint Memory::total_mem = 0;
usize Memory::areax_size = 0;

// Allocate Physical-Continuous Memory
// unit: x86 Page 0x1000
void* Memory::physical_allocate(usize siz) {
	if (siz & 0xFFF) siz = (siz & ~_IMM(0xFFF)) + 0x1000;
	void* ret = nil;
	if (map_ready) {
		ret = mem.allocate(siz, 12);
	}
	else { // not support pg-mapping
		void* ret = p_ext;
		p_ext += siz;
		return ret;
	}
	return ret;
}

#endif


// ---- LOCKED ----

Spinlock mempool_lock;

#if (_MCCA & 0xFFFF) == 0x2032
// Cortex-M: the slice left after a block starts at header+size, keep it 4-aligned
#define MEMPOOL_BLOCK_ALIGN 4
#else
#define MEMPOOL_BLOCK_ALIGN 1
#endif


// ---------------------------------------------------------
// VirtualMemory Implementation
// ---------------------------------------------------------

#if CONFIG_ENABLE_MMU
namespace uni {
	Atomic<stduint> shared_file_copy_epoch = 0;
	Atomic<stduint> shared_file_active_user_copies[2] = { 0, 0 };

	bool UserBufferAccessibleWithoutFault(ProcessBlock* process, stduint address,
		size_t length, bool write) {
		if (!process || length > ~_IMM0 - address) return false;
		if (!length) return true;
		const stduint last = (address + length - 1) & ~_IMM(PAGE_SIZE - 1);
		for (stduint page = address & ~_IMM(PAGE_SIZE - 1);;
			page += PAGE_SIZE) {
			pageint index = page;
			PageEntry* leaf = process->paging.getEntry(index);
			stduint properties = 0;
			if (!leaf || _IMM(leaf) == ~_IMM0 ||
				!leaf->DecodeLeafProperties(index.crt_level, properties) ||
				!(properties & PGPROP_present) ||
				!(properties & PGPROP_user_access) ||
				(write && !(properties & PGPROP_writable))) return false;
			if (page == last) return true;
		}
	}
}

#if _MCCA == 0x8632
struct TLBShootdownMailbox {
	stduint address = 0;
	uni::Atomic<stduint> requested = 0;
	uni::Atomic<stduint> acknowledged = 0;
};

static TLBShootdownMailbox tlb_shootdown_mailboxes[PCU_CORES_MAX];
// One owner publishes requests; waiters service their local mailbox before retrying.
static uni::Atomic<byte> tlb_shootdown_active = 0;
static stduint tlb_shootdown_sequence = 0;

static void ServiceLocalTLBShootdown() {
	const stduint core_id = Taskman::getID();
	if (core_id >= PCU_CORES_MAX) return;
	auto& mailbox = tlb_shootdown_mailboxes[core_id];
	const stduint requested = mailbox.requested.load(uni::MemoryOrder_Acquire);
	if (!requested ||
		mailbox.acknowledged.load(uni::MemoryOrder_Relaxed) == requested) return;
	RefreshVirtualAddress(mailbox.address);
	// User execution resumes only after the interrupt return or context switch reloads CR3.
	mailbox.acknowledged.store(requested, uni::MemoryOrder_Release);
}
#endif

void Memory::InvalidateProcessPage(ProcessBlock* pb, stduint address) {
	address &= ~_IMM(PAGE_SIZE - 1);
	RefreshVirtualAddress(address);
	#if _MCCA == 0x8632 && _SYS_MULTICORE
	if (!pb || !pb->paging.root_level_page || Taskman::PCU_CORES <= 1 ||
		!IC.getType()) return;

	byte expected = 0;
	while (!tlb_shootdown_active.compare_exchange(expected, 1,
		uni::MemoryOrder_Acquire, uni::MemoryOrder_Relaxed)) {
		ServiceLocalTLBShootdown();
		expected = 0;
		_ASM volatile("pause" ::: "memory");
	}

	if (!(++tlb_shootdown_sequence)) ++tlb_shootdown_sequence;
	const stduint sequence = tlb_shootdown_sequence;
	const stduint current_core = Taskman::getID();
	bool targets[PCU_CORES_MAX] = {};
	for (stduint core_id = 0; core_id < PCU_CORES_MAX; core_id++) {
		if (core_id == current_core) continue;
		auto percore = Taskman::PCU_CORES_PERCORE[core_id];
		if (!percore || percore->state != CoreState::Online ||
			percore->lapic_id == CORE_ID_INVALID) continue;
		auto& mailbox = tlb_shootdown_mailboxes[core_id];
		mailbox.address = address;
		mailbox.requested.store(sequence, uni::MemoryOrder_Release);
		targets[core_id] = true;
		Taskman::SendTLBShootdownIPI(core_id);
	}
	for (stduint core_id = 0; core_id < PCU_CORES_MAX; core_id++) {
		if (!targets[core_id]) continue;
		while (tlb_shootdown_mailboxes[core_id].acknowledged.load(
			uni::MemoryOrder_Acquire) != sequence) {
			ServiceLocalTLBShootdown();
			_ASM volatile("pause" ::: "memory");
		}
	}
	tlb_shootdown_active.store(0, uni::MemoryOrder_Release);
	#else
	(void)pb;
	#endif
}

#if _MCCA == 0x8632
void Memory::HandleTLBShootdownIPI() {
	ServiceLocalTLBShootdown();
}
#endif

static void* ResolvePrivateCowPage(ProcessBlock* pb, stduint address);
#endif

bool PrepareUserBuffer(ProcessBlock* pb, stduint address,
	size_t length, bool write, bool mapping_lock_held) {
	if (!pb || (!address && length) || length > ~_IMM0 - address) return false;
	if (!length) return true;
	#if CONFIG_ENABLE_MMU
	const stduint first_page = address & ~_IMM(0xFFF);
	const stduint last_page = (address + length - 1) & ~_IMM(0xFFF);
	for (stduint page = first_page;; page += 0x1000) {
		if (!PageIsUserAccessible(pb, page)) {
			void* physical = pb->EnsureVmaPage(page, write ?
				VirtualMemoryAccess::Write : VirtualMemoryAccess::Read);
			if (!physical && !PageIsUserAccessible(pb, page))
				return false;
		}
		pageint page_index = page;
		PageEntry* entry = pb->paging.getEntry(page_index);
		stduint properties;
		if (!entry || _IMM(entry) == ~_IMM0 ||
			!entry->DecodeLeafProperties(page_index.crt_level, properties) ||
			!(properties & PGPROP_present) ||
			!(properties & PGPROP_user_access)) return false;
		if (write && !(properties & PGPROP_writable)) {
			void* physical = nullptr;
			if (mapping_lock_held) {
				physical = uni::ResolveSharedFileWrite(pb, page);
				if (!physical) physical = ResolvePrivateCowPage(pb, page);
			}
			else {
				MutexLocal mapping_guard(&pb->mutex_mapping);
				physical = uni::ResolveSharedFileWrite(pb, page);
				if (!physical) physical = ResolvePrivateCowPage(pb, page);
			}
			if (!physical) return false;
			page_index = page;
			entry = pb->paging.getEntry(page_index);
			if (!entry || _IMM(entry) == ~_IMM0 ||
				!entry->DecodeLeafProperties(page_index.crt_level, properties) ||
				!(properties & PGPROP_present) ||
				!(properties & PGPROP_user_access) ||
				!(properties & PGPROP_writable)) return false;
		}
		if (page == last_page) break;
	}
	#else
	(void)write;
	(void)mapping_lock_held;
	#endif
	return true;
}

#if CONFIG_ENABLE_MMU
bool ProcessBlock::FindFreeVmaRange(stduint length, stduint& address) {
	#if _MCCA == 0x8664
	const stduint user_end = 0x0000800000000000ull;
	#else
	const stduint user_end = 0x80000000;
	#endif
	if (!length || (length & 0xFFF) ||
		heapbtm < 0x1000 || heapbtm > user_end - 0xFFF) return false;
	stduint candidate = (heapbtm + 0xFFF) & ~_IMM(0xFFF);
	while (candidate < user_end && length <= user_end - candidate) {
		bool occupied = false;
		for (stduint i = 0; i < vmas.Count(); i++) {
			const auto& existing = vmas[i];
			if (candidate < existing.vm_end && existing.vm_start < candidate + length) {
				candidate = existing.vm_end;
				occupied = true;
				break;
			}
		}
		if (occupied) continue;
		bool range_occupied = false;
		for (stduint page = candidate; page < candidate + length; page += 0x1000) {
			bool page_occupied;
			#if defined(_ARCH_ARM_ProfileA) && __BITS__ == 32
			pageint page_index = page;
			PageEntry* entry = paging.getEntry(page_index);
			stduint properties;
			page_occupied = entry && _IMM(entry) != ~_IMM0 &&
				(!entry->DecodeLeafProperties(page_index.crt_level, properties) ||
					(properties & PGPROP_user_access));
			#else
			page_occupied = _IMM(paging[page]) != ~_IMM0;
			#endif
			if (page_occupied) {
				candidate = page + 0x1000;
				range_occupied = true;
				break;
			}
		}
		if (!range_occupied) {
			address = candidate;
			return true;
		}
	}
	return false;
}

bool ProcessBlock::InsertVmaSorted(const VirtualMemoryArea& vma) {
	if (vma.vm_start >= vma.vm_end || ((vma.vm_start | vma.vm_end) & 0xFFF)) return false;
	for (stduint i = 0; i < vmas.Count(); i++) {
		const auto& existing = vmas[i];
		if (vma.vm_start < existing.vm_end && existing.vm_start < vma.vm_end) return false;
	}
	if (!vmas.Append(vma)) return false;
	for (stduint i = vmas.Count() - 1; i &&
		vmas[i].vm_start < vmas[i - 1].vm_start; --i) {
		vmas.Exchange(i, i - 1);
	}
	return true;
}

bool ProcessBlock::ReplaceReservedVmaRange(const VirtualMemoryArea& replacement) {
	if (replacement.vm_start >= replacement.vm_end ||
		((replacement.vm_start | replacement.vm_end) & (PAGE_SIZE - 1)) ||
		replacement.vm_reservation) return false;
	SpinlockLocal guard(&vma_lock);
	for (stduint i = 0; i < vmas.Count(); i++) {
		const VirtualMemoryArea reserved = vmas[i];
		if (replacement.vm_start < reserved.vm_start ||
			replacement.vm_end > reserved.vm_end ||
			!reserved.vm_reservation ||
			reserved.vm_type != VirtualMemoryAreaType::Anonymous ||
			reserved.vm_flags || reserved.vfile) continue;
		for (stduint page = replacement.vm_start;
			page < replacement.vm_end; page += PAGE_SIZE) {
			if (_IMM(paging[page]) != ~_IMM0) return false;
		}
		if (replacement.vm_start == reserved.vm_start &&
			replacement.vm_end == reserved.vm_end) {
			vmas[i] = replacement;
			return true;
		}
		if (replacement.vm_start == reserved.vm_start) {
			vmas[i].vm_start = replacement.vm_end;
			if (InsertVmaSorted(replacement)) return true;
			vmas[i].vm_start = reserved.vm_start;
			return false;
		}
		if (replacement.vm_end == reserved.vm_end) {
			vmas[i].vm_end = replacement.vm_start;
			if (InsertVmaSorted(replacement)) return true;
			vmas[i].vm_end = reserved.vm_end;
			return false;
		}
		VirtualMemoryArea right = reserved;
		right.vm_start = replacement.vm_end;
		vmas[i].vm_end = replacement.vm_start;
		if (!InsertVmaSorted(right)) {
			vmas[i].vm_end = reserved.vm_end;
			return false;
		}
		if (InsertVmaSorted(replacement)) return true;
		vmas.Remove(i + 1, 1);
		vmas[i].vm_end = reserved.vm_end;
		return false;
	}
	return false;
}

struct VmaFileDeleter {
	void operator()(uni::vfs_file* file) const {
		if (!file) return;
		if (file->f_inode) {
			Filesys::Close(file);
		}
		else delete file;
	}
};

using VmaFileOwner = uni::UniquePtr<uni::vfs_file, VmaFileDeleter>;

struct VmaPageReleasePlan {
	PageEntry* leaf = nullptr;
	stduint raw = 0;
	stduint address = 0;
	void* physical = nullptr;
	stduint properties = 0;
	uint64 file_offset = 0;
	uint64 shared_identity = 0;
	bool release_physical = false;
	bool unmapped = false;
};

struct VmaDeviceUnmapPlan {
	stduint address = 0;
	stduint length = 0;
};

static uni::vfs_file* CloneVmaFile(uni::vfs_file* source) {
	if (!source) return nullptr;
	auto* result = new uni::vfs_file(*source);
	if (!result) return nullptr;
	return result;
}

// Caller holds vma_lock.
static void MergeAdjacentAnonymousVmas(ProcessBlock* pb);

struct ProtectedVmaSplit {
	stduint original_index = ~_IMM0;
	stduint original_end = 0;
};

// Caller holds vma_lock; the caller retains each file clone until both splits commit.
static bool SplitProtectedVmaAt(ProcessBlock* pb, stduint boundary,
	VmaFileOwner& file_clone, ProtectedVmaSplit& split) {
	for (stduint i = 0; i < pb->vmas.Count(); i++) {
		const VirtualMemoryArea original = pb->vmas[i];
		if (boundary <= original.vm_start || boundary >= original.vm_end) continue;
		VirtualMemoryArea right = original;
		right.vm_start = boundary;
		if (original.vfile) {
			if (!file_clone) return false;
			right.file_offset += boundary - original.vm_start;
			right.vfile = file_clone.get();
		}
		pb->vmas[i].vm_end = boundary;
		if (!pb->InsertVmaSorted(right)) {
			pb->vmas[i].vm_end = original.vm_end;
			return false;
		}
		split.original_index = i;
		split.original_end = original.vm_end;
		return true;
	}
	return true;
}

// Caller holds mutex_mapping; only inspect VMA metadata while holding vma_lock.
bool ProcessBlock::CanProtectVmaRange(stduint address, stduint length, stduint prot) {
	if (!length || ((address | length) & (PAGE_SIZE - 1)) || length > ~_IMM0 - address ||
		(prot & ~(PROT_READ | PROT_WRITE | PROT_EXEC)) || (prot && !(prot & PROT_READ))) return false;
	const stduint end = address + length;
	SpinlockLocal guard(&vma_lock);
	stduint covered = address;
	for (stduint i = 0; i < vmas.Count() && covered < end; i++) {
		const auto& vma = vmas[i];
		if (vma.vm_end <= covered) continue;
		if (vma.vm_start > covered || vma.vm_type == VirtualMemoryAreaType::Device ||
			(prot & ~vma.vm_max_prot)) return false;
		// Retained mapping grants cannot authorize new shared writes after a filesystem fault.
		if ((prot & PROT_WRITE) && vma.vm_type == VirtualMemoryAreaType::File &&
			vma.vm_mode == VirtualMemoryAreaMode::Shared) {
			if (!vma.vfile || !vma.vfile->f_inode || !vma.vfile->f_inode->mount_state) return false;
			auto* fs = vma.vfile->f_inode->mount_state->filesystem;
			if (!fs || fs->getFaultState() != uni::FilesysFaultState::Healthy) return false;
		}
		#if _MCCA == 0x8632
		if (prot && vma.vm_type == VirtualMemoryAreaType::File &&
			!(vma.vm_max_prot & PROT_EXEC)) return false;
		#endif
		covered = minof(end, vma.vm_end);
	}
	return covered == end;
}

bool ProcessBlock::ProtectVmaRange(stduint address, stduint length,
	stduint flags, stduint prot) {
	if (!CanProtectVmaRange(address, length, prot)) return false;
	// Logical and hardware permissions must describe the same request before either is committed.
	stduint expected_flags = prot ? PGPROP_present | PGPROP_user_access : 0;
	if (prot & PROT_WRITE) expected_flags |= PGPROP_writable;
	#if _MCCA != 0x8632
	if (prot && !(prot & PROT_EXEC)) expected_flags |= PGPROP_nonexecutable;
	#endif
	if (flags != expected_flags) return false;
	const stduint end = address + length;
	struct ProtectionPage {
		PageEntry* leaf = nullptr;
		stduint replacement_raw = 0;
	};
	const stduint page_count = length / PAGE_SIZE;
	if (page_count > ~_IMM0 / sizeof(ProtectionPage)) return false;
	auto pages = uni::make_unique<ProtectionPage[]>(page_count);
	if (!pages) return false;
	uni::vfs_file* start_file = nullptr;
	uni::vfs_file* end_file = nullptr;
	{
		SpinlockLocal guard(&vma_lock);
		stduint covered = address;
		for (stduint i = 0; i < vmas.Count() && covered < end; i++) {
			const auto& vma = vmas[i];
			if (vma.vm_end <= covered) continue;
			if (vma.vm_start > covered ||
				vma.vm_type == VirtualMemoryAreaType::Device) return false;
			if (vma.vm_type == VirtualMemoryAreaType::File) {
				if (!vma.vfile ||
					((flags & PGPROP_present) &&
						(vma.vfile->f_mode & O_ACCMODE) == O_WRONLY) ||
					((flags & PGPROP_writable) &&
						vma.vm_mode == VirtualMemoryAreaMode::Shared &&
						(vma.vfile->f_mode & O_ACCMODE) != O_RDWR))
					return false;
			}
			if (address > vma.vm_start && address < vma.vm_end)
				start_file = vma.vfile;
			if (end > vma.vm_start && end < vma.vm_end)
				end_file = vma.vfile;
			covered = minof(end, vma.vm_end);
		}
		if (covered != end) return false;
	}
	VmaFileOwner start_clone(CloneVmaFile(start_file));
	VmaFileOwner end_clone(CloneVmaFile(end_file));
	if ((start_file && !start_clone) || (end_file && !end_clone))
		return false;
	MutexLocal copy_guard(&uni::shared_file_copy_lock);
	MutexLocal file_guard(&uni::vfs_lock);
	{
		SpinlockLocal guard(&vma_lock);
		// Preflight every resident leaf before changing any VMA or page table.
		for (stduint i = 0; i < page_count; i++) {
			const stduint page = address + i * PAGE_SIZE;
			const stduint physical = _IMM(paging[page]);
			if (physical == ~_IMM0) continue;
			pageint index = page;
			PageEntry* leaf = paging.getEntry(index);
			stduint current;
			if (!leaf || _IMM(leaf) == ~_IMM0 || index.crt_level != 0 ||
				!leaf->DecodeLeafProperties(index.crt_level, current)) return false;
			stduint next = current & ~_IMM(PGPROP_writable |
				PGPROP_user_access | PGPROP_nonexecutable);
			next |= flags & (PGPROP_user_access | PGPROP_nonexecutable);
			// A newly writable VMA still faults through the existing COW path.
			if ((flags & PGPROP_writable) && (current & PGPROP_writable))
				next |= PGPROP_writable;
			#if _MCCA != 0x8632 && _SYS_MULTICORE
			// Remote TLB invalidation is currently implemented only for x86-32.
			if (Taskman::PCU_CORES > 1 &&
				((current ^ next) & (PGPROP_writable |
					PGPROP_user_access | PGPROP_nonexecutable)))
				return false;
			#endif
			PageEntry probe;
			if (!probe.SetupAsLeaf(physical, index.crt_level, next))
				return false;
			pages[i].leaf = leaf;
			pages[i].replacement_raw = probe.raw;
		}
		ProtectedVmaSplit start_split;
		ProtectedVmaSplit end_split;
		if (!SplitProtectedVmaAt(this, address, start_clone, start_split))
			return false;
		if (!SplitProtectedVmaAt(this, end, end_clone, end_split)) {
			if (start_split.original_index != ~_IMM0) {
				// The inserted right VMA follows its original in sorted order.
				vmas.Remove(start_split.original_index + 1, 1);
				vmas[start_split.original_index].vm_end =
					start_split.original_end;
			}
			return false;
		}
		start_clone.release();
		end_clone.release();
		for (stduint i = 0; i < vmas.Count(); i++) {
			auto& vma = vmas[i];
			if (vma.vm_start >= address && vma.vm_end <= end) {
				vma.vm_flags = flags;
				vma.vm_prot = prot;
				if (flags) vma.vm_reservation = false;
			}
		}
		for (stduint i = 0; i < page_count; i++) {
			if (pages[i].leaf)
				pages[i].leaf->raw = pages[i].replacement_raw;
		}
		MergeAdjacentAnonymousVmas(this);
	}
	for (stduint page = address; page < end; page += PAGE_SIZE)
		Memory::InvalidateProcessPage(this, page);
	return true;
}

// Caller holds vma_lock.
static void MergeAdjacentAnonymousVmas(ProcessBlock* pb) {
	for (stduint i = 0; i + 1 < pb->vmas.Count();) {
		auto& left = pb->vmas[i];
		const auto& right = pb->vmas[i + 1];
		if (left.vm_type == VirtualMemoryAreaType::Anonymous &&
			right.vm_type == VirtualMemoryAreaType::Anonymous &&
			left.vm_end == right.vm_start && left.vm_flags == right.vm_flags &&
			left.vm_mode == right.vm_mode &&
			left.vm_prot == right.vm_prot && left.vm_max_prot == right.vm_max_prot &&
			left.vm_reservation == right.vm_reservation) {
			left.vm_end = right.vm_end;
			pb->vmas.Remove(i + 1, 1);
		}
		else i++;
	}
}

bool ProcessBlock::UnmapVmaRange(stduint address, stduint length) {
	if (!length || (address & (PAGE_SIZE - 1)) ||
		(length & (PAGE_SIZE - 1)) || length > ~_IMM0 - address) return false;
	const stduint end = address + length;
	stduint page_capacity = 0;
	stduint released_file_capacity = 0;
	stduint device_capacity = 0;
	bool split_file_required = false;
	{
		SpinlockLocal guard(&vma_lock);
		for (stduint i = 0; i < vmas.Count(); i++) {
			const auto& vma = vmas[i];
			const stduint overlap_begin = maxof(address, vma.vm_start);
			const stduint overlap_end = minof(end, vma.vm_end);
			if (overlap_begin >= overlap_end) continue;
			const stduint pages = (overlap_end - overlap_begin) / PAGE_SIZE;
			if (pages > ~_IMM0 - page_capacity) return false;
			page_capacity += pages;
			if (vma.vm_type == VirtualMemoryAreaType::Device) device_capacity++;
			if (vma.vm_start >= address && vma.vm_end <= end &&
				vma.vm_type == VirtualMemoryAreaType::File && vma.vfile)
				released_file_capacity++;
			if (vma.vm_start < address && vma.vm_end > end &&
				vma.vm_type == VirtualMemoryAreaType::File && vma.vfile)
				split_file_required = true;
		}
	}
	if (page_capacity > ~_IMM0 / sizeof(VmaPageReleasePlan) ||
		released_file_capacity > ~_IMM0 / sizeof(VmaFileOwner) ||
		device_capacity > ~_IMM0 / sizeof(VmaDeviceUnmapPlan)) return false;

	auto pages = page_capacity ?
		uni::make_unique<VmaPageReleasePlan[]>(page_capacity) :
		uni::UniquePtr<VmaPageReleasePlan[]>();
	auto released_files = released_file_capacity ?
		uni::make_unique<VmaFileOwner[]>(released_file_capacity) :
		uni::UniquePtr<VmaFileOwner[]>();
	auto devices = device_capacity ?
		uni::make_unique<VmaDeviceUnmapPlan[]>(device_capacity) :
		uni::UniquePtr<VmaDeviceUnmapPlan[]>();
	if ((page_capacity && !pages) ||
		(released_file_capacity && !released_files) ||
		(device_capacity && !devices)) return false;

	VmaFileOwner split_file;
	stduint page_count = 0;
	stduint device_count = 0;
	bool prepared = true;
	{
		SpinlockLocal guard(&vma_lock);
		for (stduint i = 0; i < vmas.Count() && prepared; i++) {
			const auto& vma = vmas[i];
			const stduint overlap_begin = maxof(address, vma.vm_start);
			const stduint overlap_end = minof(end, vma.vm_end);
			if (overlap_begin >= overlap_end) continue;
			if (vma.vm_type == VirtualMemoryAreaType::Device) {
				devices[device_count].address = overlap_begin;
				devices[device_count].length = overlap_end - overlap_begin;
				device_count++;
			}
			for (stduint page = overlap_begin; page < overlap_end; page += PAGE_SIZE) {
				auto& item = pages[page_count++];
				item.address = page;
				item.properties = vma.vm_flags & (PGPROP_present |
					PGPROP_writable | PGPROP_user_access | PGPROP_nonexecutable);
				item.file_offset = vma.file_offset + page - vma.vm_start;
				item.shared_identity = vma.vm_type == VirtualMemoryAreaType::File &&
					vma.vm_mode == VirtualMemoryAreaMode::Shared && vma.vfile &&
					vma.vfile->f_inode ? vma.vfile->f_inode->identity : 0;
				item.release_physical = vma.vm_type != VirtualMemoryAreaType::Device;
			}
			if (split_file_required && !split_file &&
				vma.vm_start < address && vma.vm_end > end &&
				vma.vm_type == VirtualMemoryAreaType::File && vma.vfile) {
				split_file.reset(CloneVmaFile(vma.vfile));
				if (!split_file) prepared = false;
			}
		}
	}
	if (!prepared || page_count != page_capacity ||
		device_count != device_capacity ||
		(split_file_required && !split_file)) return false;

	MutexLocal copy_guard(&uni::shared_file_copy_lock);
	// Keep an explicit UMAP intact if a dirty shared page cannot be written.
	// Exit/exec may drop its alias; the dirty cache page retains the inode pin.
	for (stduint i = 0; i < page_count; i++) {
		const auto& item = pages[i];
		if (!item.shared_identity) continue;
		bool mapped = false;
		{
			SpinlockLocal guard(&vma_lock);
			mapped = _IMM(paging[item.address]) != ~_IMM0;
		}
		if (mapped && !uni::FlushSharedFilePageWithCopyLock(item.shared_identity,
			item.file_offset)) {
			if (!force_vma_release) return false;
			plogerro("Shared file page remains dirty after process release: inode=%[64H] offset=%[x]",
				item.shared_identity, item.file_offset);
		}
	}

	stduint released_file_count = 0;
	{
		MutexLocal file_guard(&uni::vfs_lock);
		uni::VFSFileMappingPlan mapping_plan;
		if (!uni::PrepareFileUnmap(this, address, end, mapping_plan)) return false;
		for (stduint i = 0; i < device_count; i++) {
			if (!Memory::UnmapPages(paging, devices[i].address,
				devices[i].length, &vma_lock)) return false;
		}

		bool committed = true;
		{
			SpinlockLocal guard(&vma_lock);
			for (stduint i = 0; i < page_count; i++) {
				auto& item = pages[i];
				if (!item.release_physical) continue;
				item.physical = paging[item.address];
			}
			for (stduint i = 0; i < page_count; i++) {
				auto& item = pages[i];
				if (!item.release_physical || item.physical == (void*)~_IMM0) continue;
				pageint index = item.address;
				PageEntry* leaf = paging.getEntry(index);
				if (!leaf || _IMM(leaf) == ~_IMM0 || index.crt_level != 0 ||
					!leaf->DecodeLeafProperties(index.crt_level, item.properties)) {
					committed = false;
					break;
				}
				item.leaf = leaf;
			}
			if (committed) {
				for (stduint i = 0; i < page_count; ++i) {
					auto& item = pages[i];
					if (!item.leaf) continue;
					item.raw = item.leaf->raw;
					item.leaf->raw = 0;
					item.unmapped = true;
				}
				for (stduint i = 0; i < vmas.Count();) {
					auto& vma = vmas[i];
					if (vma.vm_start >= address && vma.vm_end <= end) {
						if (vma.vm_type == VirtualMemoryAreaType::File && vma.vfile) {
							released_files[released_file_count++].reset(vma.vfile);
							vma.vfile = nullptr;
						}
						vmas.Remove(i, 1);
					}
					else if (vma.vm_start < address && vma.vm_end > end) {
						VirtualMemoryArea right = vma;
						const stduint original_end = vma.vm_end;
						right.vm_start = end;
						if (vma.vm_type == VirtualMemoryAreaType::File && vma.vfile) {
							right.vfile = split_file.get();
							right.file_offset = vma.file_offset + end - vma.vm_start;
						}
						vma.vm_end = address;
						if (!InsertVmaSorted(right)) {
							vma.vm_end = original_end;
							committed = false;
							break;
						}
						if (right.vfile) split_file.release();
						i += 2;
					}
					else if (vma.vm_start < address && vma.vm_end > address) {
						vma.vm_end = address;
						i++;
					}
					else if (vma.vm_start < end && vma.vm_end > end) {
						if (vma.vm_type == VirtualMemoryAreaType::File && vma.vfile)
							vma.file_offset += end - vma.vm_start;
						vma.vm_start = end;
						i++;
					}
					else i++;
				}
			}
			if (committed) MergeAdjacentAnonymousVmas(this);
			else {
				for (stduint i = 0; i < page_count; i++) {
					const auto& item = pages[i];
					if (!item.unmapped || !item.physical ||
						item.physical == (void*)~_IMM0) continue;
					item.leaf->raw = item.raw;
				}
			}
		}
		for (stduint i = 0; i < page_count; i++)
			Memory::InvalidateProcessPage(this, pages[i].address);
		if (!committed) return false;
		uni::CommitFileUnmap(mapping_plan);
		uni::WaitForFileUserCopies();
		for (stduint i = 0; i < page_count; i++) {
			const auto& item = pages[i];
			if (item.shared_identity && item.physical &&
				item.physical != (void*)~_IMM0)
				uni::UnregisterSharedFileAlias(item.shared_identity,
					item.file_offset, this, item.address);
		}
		for (stduint i = 0; i < page_count; i++) {
			const auto& item = pages[i];
			if (!item.physical || item.physical == (void*)~_IMM0) continue;
			if (item.release_physical &&
				!Memory::ReleaseManagedPageMapping(_IMM(item.physical)))
				plogerro("Missing managed VMA page at physical address %[x]",
					item.physical);
		}
	}
	KASSERT(released_file_count == released_file_capacity);
	for (stduint i = 0; i < released_file_count; i++) {
		auto* inode = released_files[i]->f_inode.get();
		bool still_mapped = false;
		{
			SpinlockLocal guard(&vma_lock);
			for (stduint j = 0; j < vmas.Count(); j++) {
				const auto& vma = vmas[j];
				if (vma.vm_type == VirtualMemoryAreaType::File && vma.vfile &&
					vma.vfile->f_inode.get() == inode) {
					still_mapped = true;
					break;
				}
			}
		}
		if (!still_mapped) uni::UnpinMappedExecutableImage(this, inode);
	}
	return true;
}

bool ProcessBlock::ReleaseAllVmas() {
	stduint begin = 0;
	stduint end = 0;
	{
		SpinlockLocal guard(&vma_lock);
		if (!vmas.Count()) return true;
		begin = vmas[0].vm_start;
		end = vmas[0].vm_end;
		for (stduint i = 1; i < vmas.Count(); i++) {
			begin = minof(begin, vmas[i].vm_start);
			end = maxof(end, vmas[i].vm_end);
		}
	}
	force_vma_release = true;
	const bool released = end > begin && UnmapVmaRange(begin, end - begin);
	force_vma_release = false;
	if (released) return true;
	// Exit/exec must unregister mappings even when the bulk release plan cannot be allocated.
	for (;;) {
		VirtualMemoryArea vma;
		stduint vma_index = 0;
		{
			SpinlockLocal guard(&vma_lock);
			if (!vmas.Count()) return true;
			for (stduint i = 0; i < vmas.Count(); ++i)
				if (vmas[i].vm_type == VirtualMemoryAreaType::File) { vma_index = i; break; }
			vma = vmas[vma_index];
		}
		const bool shared = vma.vm_type == VirtualMemoryAreaType::File &&
			vma.vm_mode == VirtualMemoryAreaMode::Shared && vma.vfile && vma.vfile->f_inode;
		VmaFileOwner released_file;
		bool last_file_mapping = false;
		{
			MutexLocal copy_guard(&uni::shared_file_copy_lock);
			if (shared)
				for (stduint page = vma.vm_start; page < vma.vm_end; page += PAGE_SIZE)
					uni::FlushSharedFilePageWithCopyLock(vma.vfile->f_inode->identity,
						vma.file_offset + page - vma.vm_start);
			MutexLocal file_guard(&uni::vfs_lock);
			if (vma.vm_type == VirtualMemoryAreaType::Device) {
				if (!Memory::UnmapPages(paging, vma.vm_start, vma.vm_end - vma.vm_start, &vma_lock)) return false;
			}
			else for (stduint page = vma.vm_start; page < vma.vm_end; page += PAGE_SIZE) {
				stduint physical;
				{
					SpinlockLocal guard(&vma_lock);
					physical = _IMM(paging[page]);
					if (physical != ~_IMM0) {
						pageint index = page;
						auto* leaf = paging.getEntry(index);
						if (!leaf || _IMM(leaf) == ~_IMM0 || index.crt_level != 0) return false;
						leaf->raw = 0;
					}
				}
				if (physical == ~_IMM0) continue;
				Memory::InvalidateProcessPage(this, page);
				uni::WaitForFileUserCopies();
				if (shared) uni::UnregisterSharedFileAlias(vma.vfile->f_inode->identity,
					vma.file_offset + page - vma.vm_start, this, page);
				if (!Memory::ReleaseManagedPageMapping(physical)) return false;
			}
			{
				SpinlockLocal guard(&vma_lock);
				if (vma.vm_type == VirtualMemoryAreaType::File) released_file.reset(vmas[vma_index].vfile);
				vmas.Remove(vma_index);
				if (released_file) {
					last_file_mapping = true;
					for (stduint i = 0; i < vmas.Count(); ++i)
						if (vmas[i].vfile && vmas[i].vfile->f_inode.get() == released_file->f_inode.get())
							last_file_mapping = false;
				}
			}
			if (last_file_mapping) uni::ForgetFileMappings(this, released_file->f_inode.get());
		}
		if (last_file_mapping) uni::UnpinMappedExecutableImage(this, released_file->f_inode.get());
	}
}

static bool VmaAllowsAccess(const VirtualMemoryArea& vma,
	VirtualMemoryAccess access) {
	if (!(vma.vm_flags & PGPROP_present) ||
		!(vma.vm_flags & PGPROP_user_access)) return false;
	if (access == VirtualMemoryAccess::Write)
		return !!(vma.vm_prot & PROT_WRITE) && !!(vma.vm_flags & PGPROP_writable);
	if (access == VirtualMemoryAccess::Execute)
		return !!(vma.vm_prot & PROT_EXEC) && !(vma.vm_flags & PGPROP_nonexecutable);
	return true;
}

static bool PageAllowsAccess(ProcessBlock* pb, stduint address,
	VirtualMemoryAccess access, void*& physical) {
	pageint page = address;
	PageEntry* entry = pb->paging.getEntry(page);
	stduint properties;
	if (!entry || _IMM(entry) == ~_IMM0 ||
		!entry->DecodeLeafProperties(page.crt_level, properties) ||
		!(properties & PGPROP_present) ||
		!(properties & PGPROP_user_access) ||
		(access == VirtualMemoryAccess::Write && !(properties & PGPROP_writable)) ||
		(access == VirtualMemoryAccess::Execute &&
			(properties & PGPROP_nonexecutable))) return false;
	physical = pb->paging[address];
	return physical != (void*)~_IMM0;
}

static bool PageIsUserAccessible(ProcessBlock* pb, stduint address) {
	#if !(defined(_ARCH_ARM_ProfileA) && __BITS__ == 32)
	return _IMM(pb->paging[address]) != ~_IMM0;
	#else
	pageint page = address;
	PageEntry* entry = pb->paging.getEntry(page);
	stduint properties;
	const bool accessible = entry && _IMM(entry) != ~_IMM0 &&
		entry->DecodeLeafProperties(page.crt_level, properties) &&
		(properties & PGPROP_present) && (properties & PGPROP_user_access);
	return accessible;
	#endif
}

static bool RemoveInheritedKernelMapping(ProcessBlock* pb, stduint address) {
	#if !(defined(_ARCH_ARM_ProfileA) && __BITS__ == 32)
	(void)pb;
	(void)address;
	return true;
	#else
	pageint page = address;
	PageEntry* entry = pb->paging.getEntry(page);
	if (!entry || _IMM(entry) == ~_IMM0) return true;
	stduint properties;
	if (!entry->DecodeLeafProperties(page.crt_level, properties) ||
		!(properties & PGPROP_present) || (properties & PGPROP_user_access))
		return true;
	// Only replace a 4 KiB inherited leaf; section splitting is separate work.
	if (page.crt_level != 0) return false;
	if (!pb->paging.Unmap(address, PAGE_SIZE)) return false;
	RefreshVirtualAddress(address);
	return true;
	#endif
}

static void ReleaseVmaReadFile(uni::vfs_file* file) {
	if (!file) return;
	Filesys::Close(file);
}

static void* MapCachedFileVmaPage(ProcessBlock* pb, stduint address,
	VirtualMemoryAccess access, stduint expected_flags, stduint expected_prot,
	VirtualMemoryAreaMode expected_mode, uint64 file_offset,
	uni::vfs_file* read_file, VmaFaultCause* cause) {
	uni::vfs_inode* inode = read_file->f_inode.get();
	if (!inode) return nullptr;
	for (;;) {
		// An initial private snapshot must include earlier shared writes,
		// while keeping its own immutable physical page afterwards.
		if (!uni::FlushSharedFilePage(inode->identity, file_offset)) return nullptr;
		uint64 version = 0;
		stduint physical = 0;
		if (!uni::AcquireCachedFileMappingPage(inode, file_offset,
			version, physical)) return nullptr;
		if (!physical) {
			MutexLocal guard(&uni::vfs_lock);
			if (version != inode->content_version) continue;
			if (cause) *cause = VmaFaultCause::FileEnd;
			return nullptr;
		}

		void* result = nullptr;
		bool installed = false;
		bool stale = false;
		{
			MutexLocal file_guard(&uni::vfs_lock);
			if (inode->content_version != version) stale = true;
			else if (file_offset >= inode->i_size) {
				if (cause) *cause = VmaFaultCause::FileEnd;
			}
			else {
				SpinlockLocal guard(&pb->vma_lock);
				for (stduint i = 0; i < pb->vmas.Count(); i++) {
					const auto& vma = pb->vmas[i];
					if (address < vma.vm_start || address >= vma.vm_end) continue;
					if (vma.vm_type != VirtualMemoryAreaType::File ||
						vma.vm_mode != expected_mode || vma.vm_flags != expected_flags ||
						vma.vm_prot != expected_prot ||
						((vma.vm_flags & PGPROP_writable) &&
							vma.vm_mode != VirtualMemoryAreaMode::Private) ||
						!VmaAllowsAccess(vma, access) || !vma.vfile ||
						vma.vfile->f_inode.get() != inode ||
						address - vma.vm_start + vma.file_offset != file_offset) break;
					if (_IMM(pb->paging[address]) != ~_IMM0) {
						PageAllowsAccess(pb, address, access, result);
						break;
					}
					const stduint properties = vma.vm_flags & (PGPROP_present |
						PGPROP_user_access | PGPROP_nonexecutable);
					if (pb->paging.Map(address, physical, PAGE_SIZE,
						PAGESIZE_4KB, properties)) {
						RefreshVirtualAddress(address);
						// A private write continues into COW after installing this read-only page.
						result = access == VirtualMemoryAccess::Write ?
							nullptr : (void*)physical;
						installed = true;
					}
					break;
				}
			}
		}
		if (!installed) {
			const bool released = Memory::ReleaseManagedPageMapping(physical);
			KASSERT(released);
		}
		if (stale) continue;
		return result;
	}
}

void* ProcessBlock::EnsureVmaPage(stduint address, VirtualMemoryAccess access, VmaFaultCause* cause) {
	if (cause) *cause = VmaFaultCause::None;
	address &= ~_IMM(0xFFF);
	VirtualMemoryAreaType expected_type = VirtualMemoryAreaType::Anonymous;
	VirtualMemoryAreaMode expected_mode = VirtualMemoryAreaMode::Private;
	stduint expected_flags = 0;
	stduint expected_prot = PROT_NONE;
	uint64 expected_file_offset = 0;
	bool file_backed = false;
	bool found = false;
	{
		SpinlockLocal guard(&vma_lock);
		for (stduint i = 0; i < vmas.Count(); i++) {
			const auto& vma = vmas[i];
			if (address < vma.vm_start || address >= vma.vm_end) continue;
			if (vma.vm_type == VirtualMemoryAreaType::Device ||
				!VmaAllowsAccess(vma, access)) return nullptr;
			void* physical;
			if (PageIsUserAccessible(this, address))
				return PageAllowsAccess(this, address, access, physical) ? physical : nullptr;
			expected_type = vma.vm_type;
			expected_mode = vma.vm_mode;
			expected_flags = vma.vm_flags;
			expected_prot = vma.vm_prot;
			found = true;
			file_backed = vma.vm_type == VirtualMemoryAreaType::File;
			if (file_backed) {
				if (!vma.vfile) return nullptr;
				expected_file_offset = address - vma.vm_start + vma.file_offset;
			}
			break;
		}
	}
	if (!found) return nullptr;

	uni::vfs_file* read_file = nullptr;
	if (file_backed) {
		read_file = new uni::vfs_file();
		if (!read_file) return nullptr;
		bool retained = false;
		bool raced = false;
		bool raced_allowed = false;
		void* raced_physical = nullptr;
		{
			SpinlockLocal guard(&vma_lock);
			for (stduint i = 0; i < vmas.Count(); i++) {
				const auto& vma = vmas[i];
				if (address < vma.vm_start || address >= vma.vm_end) continue;
				void* physical = nullptr;
				if (PageIsUserAccessible(this, address)) {
					raced = true;
					raced_allowed = VmaAllowsAccess(vma, access) && PageAllowsAccess(this, address, access, physical);
					raced_physical = physical;
					break;
				}
				if (vma.vm_type != expected_type || vma.vm_mode != expected_mode ||
					vma.vm_flags != expected_flags || vma.vm_prot != expected_prot ||
					!VmaAllowsAccess(vma, access) ||
					!vma.vfile || address - vma.vm_start + vma.file_offset !=
						expected_file_offset) break;
				// Snapshot file data only; the temporary retains its own mutex.
				read_file->f_inode = vma.vfile->f_inode;
				read_file->f_pos = vma.vfile->f_pos;
				read_file->f_mode = vma.vfile->f_mode.load();
				read_file->f_enum_state = vma.vfile->f_enum_state;
				retained = true;
				break;
			}
		}
		if (raced) {
			delete read_file;
			return raced_allowed ? raced_physical : nullptr;
		}
		if (!retained) {
			delete read_file;
			return nullptr;
		}
	}
	if (file_backed && read_file && read_file->f_inode) {
		bool beyond;
		{
			MutexLocal guard(&uni::vfs_lock);
			beyond = expected_file_offset >= read_file->f_inode->i_size;
		}
		if (beyond) {
			if (cause) *cause = VmaFaultCause::FileEnd;
			ReleaseVmaReadFile(read_file);
			return nullptr;
		}
	}
	if (file_backed && expected_mode == VirtualMemoryAreaMode::Private) {
		void* result = MapCachedFileVmaPage(this, address, access,
			expected_flags, expected_prot, expected_mode, expected_file_offset, read_file, cause);
		ReleaseVmaReadFile(read_file);
		return result;
	}
	if (file_backed && expected_mode == VirtualMemoryAreaMode::Shared) {
		void* result = uni::MapSharedFileVmaPage(this, address, access,
			expected_flags, expected_prot, expected_file_offset, read_file->f_inode.get(), cause);
		ReleaseVmaReadFile(read_file);
		return result;
	}

	void* physical = mempool.allocate(0x1000, 12);
	if (!physical || physical == (void*)~_IMM0) {
		ReleaseVmaReadFile(read_file);
		return nullptr;
	}
	MemSet(physical, 0, 0x1000);
	if (read_file && read_file->f_inode &&
		expected_file_offset < read_file->f_inode->i_size) {
		stduint read_length = minof(_IMM(0x1000),
			read_file->f_inode->i_size - expected_file_offset);
		read_file->f_pos = expected_file_offset;
		if (Filesys::Read(read_file, physical, read_length) !=
			(stdsint)read_length) {
			mempool.deallocate(physical, 0x1000);
			ReleaseVmaReadFile(read_file);
			return nullptr;
		}
	}
	if (!Memory::AdoptManagedPage(_IMM(physical), file_backed ?
		ManagedPageSource::File : ManagedPageSource::Anonymous)) {
		ReleaseVmaReadFile(read_file);
		return nullptr;
	}

	void* result = nullptr;
	{
		SpinlockLocal guard(&vma_lock);
		for (stduint i = 0; i < vmas.Count(); i++) {
			const auto& vma = vmas[i];
			if (address < vma.vm_start || address >= vma.vm_end) continue;
			if (!VmaAllowsAccess(vma, access)) break;
			if (PageIsUserAccessible(this, address)) {
				PageAllowsAccess(this, address, access, result);
				break;
			}
			if (vma.vm_type != expected_type || vma.vm_mode != expected_mode ||
				vma.vm_flags != expected_flags || vma.vm_prot != expected_prot) break;
			if (file_backed && (!vma.vfile || !read_file ||
				vma.vfile->f_inode.get() != read_file->f_inode.get() ||
				address - vma.vm_start + vma.file_offset != expected_file_offset)) break;
			stduint properties = vma.vm_flags & (PGPROP_present |
				PGPROP_writable | PGPROP_user_access | PGPROP_nonexecutable);
			if (RemoveInheritedKernelMapping(this, address) &&
				paging.Map(address, (stduint)physical, 0x1000,
				PAGESIZE_4KB, properties)) {
				RefreshVirtualAddress(address);
				result = physical;
				physical = nullptr;
			}
			break;
		}
	}
	if (physical) Memory::ReleaseManagedPageMapping(_IMM(physical));
	ReleaseVmaReadFile(read_file);
	return result;
}

static bool ReadPrivateCowPage(ProcessBlock* pb, stduint address,
	stduint& physical_address, stduint& properties,
	VirtualMemoryAreaType& vma_type) {
	SpinlockLocal guard(&pb->vma_lock);
	for (stduint i = 0; i < pb->vmas.Count(); i++) {
		const auto& vma = pb->vmas[i];
		if (address < vma.vm_start || address >= vma.vm_end) continue;
		if (vma.vm_mode != VirtualMemoryAreaMode::Private ||
			(vma.vm_type != VirtualMemoryAreaType::Anonymous &&
				vma.vm_type != VirtualMemoryAreaType::File) ||
			!VmaAllowsAccess(vma, VirtualMemoryAccess::Write)) return false;
		pageint page = address;
		PageEntry* entry = pb->paging.getEntry(page);
		if (!entry || _IMM(entry) == ~_IMM0 || page.crt_level != 0 ||
			!entry->DecodeLeafProperties(page.crt_level, properties) ||
			!(properties & PGPROP_present) ||
			!(properties & PGPROP_user_access) ||
			(properties & PGPROP_writable)) return false;
		physical_address = _IMM(pb->paging[address]);
		vma_type = vma.vm_type;
		return physical_address != ~_IMM0;
	}
	return false;
}

static bool ReplacePrivateCowPage(ProcessBlock* pb, stduint address,
	VirtualMemoryAreaType expected_type,
	stduint expected_physical, stduint expected_properties,
	stduint replacement_physical) {
	SpinlockLocal guard(&pb->vma_lock);
	for (stduint i = 0; i < pb->vmas.Count(); i++) {
		const auto& vma = pb->vmas[i];
		if (address < vma.vm_start || address >= vma.vm_end) continue;
		if (vma.vm_type != expected_type ||
			vma.vm_mode != VirtualMemoryAreaMode::Private ||
			!VmaAllowsAccess(vma, VirtualMemoryAccess::Write)) return false;
		pageint page = address;
		PageEntry* entry = pb->paging.getEntry(page);
		stduint current_properties;
		if (!entry || _IMM(entry) == ~_IMM0 || page.crt_level != 0 ||
			!entry->DecodeLeafProperties(page.crt_level, current_properties) ||
			current_properties != expected_properties ||
			_IMM(pb->paging[address]) != expected_physical) return false;
		PageEntry replacement;
		if (!replacement.SetupAsLeaf(replacement_physical, page.crt_level,
			expected_properties | PGPROP_writable)) return false;
		entry->raw = replacement.raw;
		return true;
	}
	return false;
}

// The caller holds pb->mutex_mapping.
static void* ResolvePrivateCowPageUnlocked(ProcessBlock* pb, stduint address) {
	stduint old_physical;
	stduint old_properties;
	VirtualMemoryAreaType vma_type;
	if (!ReadPrivateCowPage(pb, address, old_physical, old_properties,
		vma_type))
		return nullptr;

	ManagedPageInfo old_page;
	if (!Memory::QueryManagedPage(old_physical, old_page) ||
		(vma_type == VirtualMemoryAreaType::Anonymous &&
			old_page.source != ManagedPageSource::Anonymous) ||
		(vma_type == VirtualMemoryAreaType::File &&
			old_page.source != ManagedPageSource::File &&
			old_page.source != ManagedPageSource::Anonymous) ||
		!old_page.mapping_refs) return nullptr;

	// A file-origin page must be copied even after cache eviction.
	if (old_page.source == ManagedPageSource::Anonymous &&
		old_page.mapping_refs == 1 && !old_page.cache_refs) {
		if (!ReplacePrivateCowPage(pb, address, vma_type, old_physical,
			old_properties, old_physical)) return nullptr;
		Memory::InvalidateProcessPage(pb, address);
		return (void*)old_physical;
	}

	void* new_physical = mempool.allocate(PAGE_SIZE, 12);
	if (!new_physical || new_physical == (void*)~_IMM0) return nullptr;
	if (MemCopyP(new_physical, kernel_paging, (void*)old_physical,
		kernel_paging, PAGE_SIZE) != PAGE_SIZE) {
		mempool.deallocate(new_physical, PAGE_SIZE);
		return nullptr;
	}
	if (!Memory::AdoptManagedPage(_IMM(new_physical),
		ManagedPageSource::Anonymous)) return nullptr;
	if (!ReplacePrivateCowPage(pb, address, vma_type, old_physical,
		old_properties, _IMM(new_physical))) {
		Memory::ReleaseManagedPageMapping(_IMM(new_physical));
		return nullptr;
	}
	Memory::InvalidateProcessPage(pb, address);
	if (vma_type == VirtualMemoryAreaType::File) uni::WaitForFileUserCopies();
	if (!Memory::ReleaseManagedPageMapping(old_physical)) KASSERT(false);
	return new_physical;
}

// Caller holds vfs_lock; take only the process VMA spinlock while checking EOF.
static bool FileVmaEndsBefore(ProcessBlock* process, stduint address, VirtualMemoryAccess access) {
	SpinlockLocal guard(&process->vma_lock);
	for (stduint i = 0; i < process->vmas.Count(); ++i) {
		const auto& vma = process->vmas[i];
		if (address < vma.vm_start || address >= vma.vm_end) continue;
		return vma.vm_type == VirtualMemoryAreaType::File && VmaAllowsAccess(vma, access) &&
			vma.vfile && vma.vfile->f_inode &&
			uint64(vma.file_offset) + uint64(address - vma.vm_start) >= vma.vfile->f_inode->i_size;
	}
	return false;
}

static void* ResolvePrivateCowPage(ProcessBlock* pb, stduint address) {
	stduint physical, properties;
	VirtualMemoryAreaType type;
	if (!ReadPrivateCowPage(pb, address, physical, properties, type)) return nullptr;
	if (type == VirtualMemoryAreaType::File) {
		MutexLocal copy_guard(&uni::shared_file_copy_lock);
		MutexLocal file_guard(&uni::vfs_lock);
		if (FileVmaEndsBefore(pb, address, VirtualMemoryAccess::Write)) return nullptr;
		return ResolvePrivateCowPageUnlocked(pb, address);
	}
	return ResolvePrivateCowPageUnlocked(pb, address);
}

void* ProcessBlock::ResolveVmaFault(stduint address,
	VirtualMemoryAccess access, bool protection_fault, VmaFaultCause* cause) {
	if (cause) *cause = VmaFaultCause::None;
	address &= ~_IMM(PAGE_SIZE - 1);
	MutexLocal mapping_guard(&mutex_mapping);
	for (;;) {
		uni::SharedPtr<uni::vfs_inode> fault_inode;
		uint64 version = 0;
		{
			MutexLocal file_guard(&uni::vfs_lock);
			SpinlockLocal guard(&vma_lock);
			for (stduint i = 0; i < vmas.Count(); ++i) {
				const auto& vma = vmas[i];
				if (address < vma.vm_start || address >= vma.vm_end) continue;
				if (vma.vm_type != VirtualMemoryAreaType::File || !VmaAllowsAccess(vma, access) ||
					!vma.vfile || !vma.vfile->f_inode) break;
				fault_inode = vma.vfile->f_inode;
				version = fault_inode->content_version;
				if (uint64(vma.file_offset) + uint64(address - vma.vm_start) >= fault_inode->i_size) {
					if (cause) *cause = VmaFaultCause::FileEnd;
					return nullptr;
				}
				break;
			}
		}
		VmaFaultCause result = VmaFaultCause::None;
		if (!protection_fault) {
			void* physical = EnsureVmaPage(address, access, &result);
			if (cause) *cause = result;
			if (physical || result == VmaFaultCause::FileEnd) return physical;
		}
		if (access == VirtualMemoryAccess::Write) {
			if (void* shared = uni::ResolveSharedFileWrite(this, address)) return shared;
			if (void* private_page = ResolvePrivateCowPage(this, address)) return private_page;
		}
		{
			MutexLocal file_guard(&uni::vfs_lock);
			if (FileVmaEndsBefore(this, address, access)) {
				if (cause) *cause = VmaFaultCause::FileEnd;
				return nullptr;
			}
			if (!fault_inode || fault_inode->content_version == version) return nullptr;
		}
		protection_fault = false;
	}
}

extern "C" void* kernel_prefault_page(ProcessBlock* pb, stduint address,
	bool write) {
	return pb ? pb->EnsureVmaPage(address, write ?
		VirtualMemoryAccess::Write : VirtualMemoryAccess::Read) : nullptr;
}
#endif

void ProcessBlock::ReleaseLoadslices() {
	#if CONFIG_ENABLE_MMU
	for0a(i, load_slices) {
		if (!load_slices[i].length) continue;
		const stduint begin = load_slices[i].address & ~_IMM(PAGE_SIZE - 1);
		const stduint end = (load_slices[i].address + load_slices[i].length +
			PAGE_SIZE - 1) & ~_IMM(PAGE_SIZE - 1);
		bool slice_released = true;
		for (stduint address = begin; address < end; address += PAGE_SIZE) {
			void* physical;
			bool unmapped = false;
			{
				SpinlockLocal guard(&vma_lock);
				physical = paging[address];
				if (physical != (void*)~_IMM0)
					unmapped = paging.Unmap(address, PAGE_SIZE);
			}
			if (physical != (void*)~_IMM0) {
				if (!unmapped) {
					slice_released = false;
					plogerro("Failed to release ELF page at VA=%[x]", address);
					continue;
				}
				RefreshVirtualAddress(address);
				if (!Memory::ReleaseManagedPageMapping(_IMM(physical)))
					plogerro("Missing managed ELF page at physical address %[x]",
						physical);
			}
		}
		if (slice_released) {
			load_slices[i].address = 0;
			load_slices[i].length = 0;
		}
	}
	#else
	for0a(i, load_slices) {
		if (!load_slices[i].length) continue;
		mempool.deallocate((void*)load_slices[i].address,
			load_slices[i].length);
		load_slices[i].address = 0;
		load_slices[i].length = 0;
	}
	#endif
}




// ---------------------------------------------------------
// LockedAllocator Implementation
// - “Atomic exclusive access to the DDR-resident lock word was rejected by the current access path before the MMU was enabled.”---------------------------------------------------------


void* LockedAllocator::allocate(stduint size, stduint alignment, stduint boundary) {
	#if MEMPOOL_BLOCK_ALIGN > 1
	if (size & (MEMPOOL_BLOCK_ALIGN - 1)) size = (size + MEMPOOL_BLOCK_ALIGN) & ~(stduint)(MEMPOOL_BLOCK_ALIGN - 1);
	#endif
	#if defined(_MPU_STM32MP13) && defined(_ARCH_ARM_ProfileA) && ((_MCCA & 0xFF00) == 0x2000)
	if (!map_ready) return base_allocator->allocate(size, alignment, boundary);
	#endif
	bool old_if = mempool_lock.Acquire();
	void* ret = base_allocator->allocate(size, alignment, boundary);
	mempool_lock.Release(old_if);
	return ret;
}
bool LockedAllocator::deallocate(void* ptr, stduint size) {
	if (!ptr) return false;
	#if MEMPOOL_BLOCK_ALIGN > 1
	if (size & (MEMPOOL_BLOCK_ALIGN - 1)) size = (size + MEMPOOL_BLOCK_ALIGN) & ~(stduint)(MEMPOOL_BLOCK_ALIGN - 1);
	#endif
	#if defined(_MPU_STM32MP13) && defined(_ARCH_ARM_ProfileA) && ((_MCCA & 0xFF00) == 0x2000)
	if (!map_ready) return base_allocator->deallocate(ptr, size);
	#endif
	bool old_if = mempool_lock.Acquire();
	bool ret = base_allocator->deallocate(ptr, size);
	mempool_lock.Release(old_if);
	return ret;
}

bool LockedAllocator::Reserve(const Slice& slice) {
	bool old_if = mempool_lock.Acquire();
	bool ret = base_allocator->Reserve(slice);
	mempool_lock.Release(old_if);
	return ret;
}

// ---- INTERFACE ----

#if 1
#if _MCCA == 0x8632
void* (*uni::_physical_allocate)(stduint size) = 0;
#endif

void* Memory::allocate(stduint siz, stduint alignment, stduint boundary) {
	if (!map_ready) {
		plogerro("no pg-mapping");
		return nullptr;
	}
	return mempool.allocate(siz, alignment, boundary);
}
bool Memory::deallocate(void* ptr, stduint size _Comment(zero_for_block)) {
	if (!map_ready) {
		return false;
	}
	return mempool.deallocate(ptr, size);
}

#endif

// ---- PAGING ----

#if CONFIG_ENABLE_MMU
Paging kernel_paging;
#endif

// ---- SEGMENT ----

#if (_MCCA & 0xFF00) == 0x8600

uint64 GDT_LIST[]{
	0x0000000000000000ull,//(SegNull) Ring0
	0x000F9A000000FFFFull,//(SegCo16) Ring0
	0x0020980000000000ull,//(SegCo64) Ring0
	0x00CF92000000FFFFull,//(SegData) Ring0
	0x00CF9A000000FFFFull,//(SegCo32) Ring0
	0x00CFF2000000FFFFull,//(Rg3Data) Ring3
	0x0020FA0000000000ull,//(Rg3Code) Ring3
	0x0000000000000000ull,//(SegCall) Ring3
	0x0000000000000000ull,//(SegGldt) Ring3
	#if __BITS__ == 64
	0x0000000000000000ull,
	#endif
	0x0000890000000000ull,//(SegTTS0) Ring0
	#if __BITS__ == 64
	0x0000000000000000ull,
	#endif
};// no address and limit for x64

#endif

#if (_MCCA & 0xFF00) == 0x8600
_ESYM_C void RefreshGDT();
// previous GDT may be broken, omit __asm("sgdt _buf");

void GDT_Init() {
	(*mecocoa_global).gdt_ptr = (mec_gdt*)(0x600);
	MemCopyN(mecocoa_global->gdt_ptr, GDT_LIST, sizeof(GDT_LIST));
	#if _MCCA == 0x8632
	mecocoa_global->gdt_ptr->rout.setModeCall(mglb(Handint_SYSCALL_Entry), SegCo32);
	mecocoa_global->gdt_ptr->cor3 = mecocoa_global->gdt_ptr->code;
	mecocoa_global->gdt_ptr->cor3.DPL = 3;
	#elif _MCCA == 0x8664
	mecocoa_global->gdt_ptr->cor1 = mecocoa_global->gdt_ptr->cor3;
	mecocoa_global->gdt_ptr->cor1.DPL = 1;
	mecocoa_global->gdt_ptr->dar1 = mecocoa_global->gdt_ptr->dar3;
	mecocoa_global->gdt_ptr->dar1.DPL = 1;
	#endif
	loadGDT(_IMM(mecocoa_global->gdt_ptr), mecocoa_global->gdt_len = sizeof(mec_gdt) - 1);
	#if _MCCA == 0x8632
	RefreshGDT();
	#elif _MCCA == 0x8664
	setDSAll(SegData);
	setCSSS(SegCo64, SegData);
	#endif
}
void GDT_Next() {
	(*mecocoa_global).gdt_ptr = (mec_gdt*)mglb(0x600);
	loadGDT(_IMM(mecocoa_global->gdt_ptr), mecocoa_global->gdt_len = sizeof(mec_gdt) - 1);
	#if _MCCA == 0x8632
	RefreshGDT();
	#elif _MCCA == 0x8664
	setDSAll(SegData);
	setCSSS(SegCo64, SegData);
	#endif
}

word GDT_GetNumber() {
	return (mecocoa_global->gdt_len + 1) / 8;
}

// allocate and apply, return the allocated number
word GDT_Alloc() {
	word ret = mecocoa_global->gdt_len + 1;
	loadGDT(_IMM(mecocoa_global->gdt_ptr), mecocoa_global->gdt_len += 8);
	return ret;
}
#endif

// ---- DMA LOW POOL (< 16MB) ----
#if (_MCCA & 0xFF00) == 0x8600
MempoolLowdma dma_low_pool;

stduint MempoolLowdma::Expand() {
	if (!base_phys) return 0;
	if (uint64(Memory::total_memsize) + reserved_bytes <= 0x02000000)
		return reserved_bytes;
	const stduint limit = minof(base_phys + 0x00800000u, stduint(0x01000000));
	page_count = (limit - base_phys) >> 12;
	uni::Bitmap pool_pages(pool_page_bits, sizeof(pool_page_bits));
	// Boot-only, after all parsers: existing allocations remain in the normal mempool.
	for0(i, page_count - 16) {
		const stduint page = i + 16;
		if (!mempool.Reserve(Slice{ base_phys + (page << 12), 0x1000 })) continue;
		pool_pages.setof(page);
		reserved_bytes += 0x1000;
		Memory::total_memsize -= 0x1000;
	}
	return reserved_bytes;
}

void* MempoolLowdma::Allocate(stduint bytes) {
	if (!base_phys || !bytes || bytes > 0x10000) return nullptr;
	stduint pages = (bytes + 0xFFF) >> 12;
	SpinlockLocal guard(&lock);
	uni::Bitmap pool_pages(pool_page_bits, sizeof(pool_page_bits));
	uni::Bitmap used_pages(page_bitmap, sizeof(page_bitmap));
	// Keep the existing 64KB transfer boundary for every returned buffer.
	for0(window, page_count >> 4) {
		for0(i, 17 - pages) {
			const stduint first = (window << 4) + i;
			stduint count = 0;
			while (count < pages && pool_pages.bitof(first + count) &&
				!used_pages.bitof(first + count)) ++count;
			if (count != pages) continue;
			for0(page, pages) used_pages.setof(first + page);
			return reinterpret_cast<void*>(base_phys + (first << 12));
		}
	}
	return nullptr;
}

bool MempoolLowdma::Deallocate(void* ptr, stduint bytes) {
	stduint addr = reinterpret_cast<stduint>(ptr);
	if (!base_phys || addr < base_phys || (addr & 0xFFF) || bytes > 0x10000)
		return false;
	stduint start_page = (addr - base_phys) >> 12;
	stduint pages = bytes ? ((bytes + 0xFFF) >> 12) : 1;
	if (start_page >= page_count || pages > page_count - start_page ||
		(start_page & 15) + pages > 16) return false;
	SpinlockLocal guard(&lock);
	uni::Bitmap pool_pages(pool_page_bits, sizeof(pool_page_bits));
	uni::Bitmap used_pages(page_bitmap, sizeof(page_bitmap));
	for0(page, pages) {
		if (!pool_pages.bitof(start_page + page) ||
			!used_pages.bitof(start_page + page)) return false;
	}
	for0(page, pages) used_pages.setof(start_page + page, false);
	return true;
}

#endif

// ---- STDLIB ----

#if 1
static size_t GetDefaultAllocationAlignment(size_t size) {
	if (!size) return 1;
	const size_t natural_alignment = size & (~size + 1);
	constexpr size_t maximum_alignment = __STDCPP_DEFAULT_NEW_ALIGNMENT__;
	return minof(natural_alignment, maximum_alignment);
}

// linear allocator
_ESYM_C void* malloc(size_t size) {
	#if (_MCCA & 0xFF00) == 0x2000 // ARM, TODO RV
	const size_t alignment = GetDefaultAllocationAlignment(size);
	auto ret = (mempool.allocate(size, intlog2_iexpo(alignment)));
	#else
	auto ret = (mempool.allocate(size));
	#endif
	if (!ret)
		printlog(ret ? _LOG_INFO : _LOG_ERROR, "malloc %u at 0x%[x]", size, ret);
	else
		MemSet(ret, 0xCC, size);// DEBUG
	return ret;
}
_ESYM_C void* calloc(size_t nmemb, size_t size) {
	// ploginfo("calloc %u %u", nmemb, size);
	void* ret = malloc(nmemb * size);
	if (ret) MemSet(ret, 0, nmemb * size);
	return ret;
}

void* operator new(size_t size) {
	const size_t alignment = GetDefaultAllocationAlignment(size);
	return mempool.allocate(size, intlog2_iexpo(alignment));
}
void* operator new[](size_t size) {
	const size_t alignment = GetDefaultAllocationAlignment(size);
	return mempool.allocate(size, intlog2_iexpo(alignment));
}
void* operator new(size_t size, std::align_val_t alignment) {
	const size_t value = static_cast<size_t>(alignment);
	return mempool.allocate(size, intlog2_iexpo(value));
}
void* operator new[](size_t size, std::align_val_t alignment) {
	const size_t value = static_cast<size_t>(alignment);
	return mempool.allocate(size, intlog2_iexpo(value));
}
// Nonthrowing allocation lets a new-expression skip construction when the pool is exhausted.
void* operator new(size_t size, const std::nothrow_t&) noexcept {
	return mempool.allocate(size, intlog2_iexpo(GetDefaultAllocationAlignment(size)));
}
void* operator new[](size_t size, const std::nothrow_t&) noexcept {
	return mempool.allocate(size, intlog2_iexpo(GetDefaultAllocationAlignment(size)));
}
void* operator new(size_t size, std::align_val_t alignment, const std::nothrow_t&) noexcept {
	return mempool.allocate(size, intlog2_iexpo(static_cast<size_t>(alignment)));
}
void* operator new[](size_t size, std::align_val_t alignment, const std::nothrow_t&) noexcept {
	return mempool.allocate(size, intlog2_iexpo(static_cast<size_t>(alignment)));
}
void operator delete(void* p, const std::nothrow_t&) noexcept { free(p); }
void operator delete[](void* p, const std::nothrow_t&) noexcept { free(p); }
void operator delete(void* p, std::align_val_t, const std::nothrow_t&) noexcept { free(p); }
void operator delete[](void* p, std::align_val_t, const std::nothrow_t&) noexcept { free(p); }
void operator delete(void* p, std::align_val_t) noexcept { free(p); }
void operator delete(void* p) {
	free(p);
}
void operator delete[](void* p) {
	free(p);
}
void operator delete[](void* p, std::align_val_t) noexcept {
	free(p);
}
void operator delete(void* ptr, stduint size) noexcept {
	// ploginfo("delete[](%[x], %[x])", ptr, size);
	if (!mempool.deallocate(ptr, size)) plogerro("del BAD");
	// if (!mempool.deallocate(ptr)) plogerro("del BAD");
}
void operator delete[](void* ptr, stduint size) {
	::operator delete(ptr, size);
}
void operator delete(void* ptr, stduint size, std::align_val_t) noexcept { ::operator delete(ptr, size); }
//
_ESYM_C void free(void* p) {
	if (!p) return;
	bool a = (mempool.deallocate(p));
	if (!a) printlog(a ? _LOG_INFO: _LOG_ERROR, "mfree 0x%[x]", p);
}
_ESYM_C void memf(void* ptr) { free(ptr); }

_ESYM_C void* realloc(void* ptr, size_t size) {
	if (!ptr) return malloc(size);
	if (!size) {
		free(ptr);
		return nullptr;
	}
	struct Header {
		stduint size;
		stduint prop;
	};
	Header* header = (Header*)ptr - 1;
	if (header->prop != _IMM(0xFEDC5AA5)) {
		return nullptr;
	}
	size_t old_size = header->size;
	if (old_size >= size) {
		return ptr;
	}
	void* new_ptr = malloc(size);
	if (new_ptr) {
		MemCopyN(new_ptr, ptr, old_size);
		free(ptr);
	}
	return new_ptr;
}
#endif


