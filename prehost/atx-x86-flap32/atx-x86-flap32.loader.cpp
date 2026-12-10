// ASCII g++ TAB4 LF
// Docutitle: Loader for FLAP32 or LONG64
// Codifiers: @dosconio, @ArinaMgk
// Copyright: Dosconio Mecocoa, BSD 3-Clause License
#include "../../include/mecocoa.hpp"

#include <c/format/ELF.h>
#include <c/storage/harddisk.h>
#include <c/format/filesys/FAT.h>



void Memory::clear_bss() { MemSet(&BSS_ENTO, &BSS_ENDO - &BSS_ENTO, 0); }

void temp_init() {
	_logstyle = _LOG_STYLE_NONE;
	_pref_info = "[Mecocoa]";
}

OstreamTrait* con0_out;// TTY0

// use before loading elf-kernel
#define ROOT_DRIVE_FAT0 0
#define ROOT_PART_FAT0  4
#define single_sector  ((byte*)0x100000)
#define fatable_sector ((byte*)0x100200)
#define hdinfo_addr    ((byte*)0x100400)
#define kernel_addr    ((byte*)0x2800000)
#define loader_stkbtm  ((byte*)0x2200000)

// temp
#define paging_addr    ((byte*)0x200000)

static FAT_FileHandle filhan;

namespace uni {
	bool LoadGPTPartitions(StorageTrait& base, HD_Info& hdi, byte* block_buf) {
		return false;
	}
}

uint64 GDT64[]{
	0x0000000000000000ull,//(SegNull) Ring0
	0x000F9A000000FFFFull,//(SegCo16) Ring0
	0x0020980000000000ull,//(SegCo64) Ring0
	0x00CF92000000FFFFull,//(SegData) Ring0
	0x00CF9A000000FFFFull,//(SegCo32) Ring0
};// no address and limit for x64

_ESYM_C void B32_LoadKer32();
_ESYM_C void B32_LoadMod64();
void (*entry_kernel)() = nullptr;

void body() {
	bool support_ia32e = false;
	temp_init();
	BareConsole Console(80, 50, _VIDEO_ADDR_BUFFER); con0_out = &Console;
	Console.setShowY(0, 25);
	Harddisk_PATA hdisk(ROOT_DRIVE_FAT0);
	hdisk.Reset();

	MemSet((void*)hdinfo_addr, 0, sizeof(HD_Info));
	DiscPartition::Partition(hdisk, *(HD_Info*)hdinfo_addr, single_sector, 5);
	DiscPartition part_fat0(hdisk, ROOT_PART_FAT0);
	FilesysFAT pfs_fat0(32, part_fat0, single_sector, fatable_sector);
	FilesysSearchArgs args = { &filhan, nullptr, nullptr, nullptr };
	if (!pfs_fat0.loadfs()) {
		plogerro("FAT0 loadfs failed"); _ASM("hlt");
	}
	// HDISK + FAT + ELF
	// if   mx64.elf exists, load, switch to IA-32e and transfer to mx64.elf
	// elif mx86.elf exists, load, transfer to mx86.elf
	support_ia32e = IfSupport_IA32E();
	ploginfo("[IA32E] %s", support_ia32e ? "Supported" : "No");
	if (support_ia32e && pfs_fat0.search("mx64.elf", &args)) {
		printlog(_LOG_INFO, "Found : long64 %[x]", filhan.size);
		auto len = pfs_fat0.readfl(&filhan, Slice64{ 0,filhan.size }, kernel_addr);
		printlog(_LOG_INFO, "Loaded: long64 %[x]", len);
	}
	else if (pfs_fat0.search("mx86.elf", &args)) {
		printlog(_LOG_INFO, "Found : flap32");
		support_ia32e = false;
		pfs_fat0.readfl(&filhan, Slice64{ 0,filhan.size }, kernel_addr);
	}
	else {
		printlog(_LOG_ERROR, "Kernel not found");
		_ASM("HLT");
	}

	if (support_ia32e) {
		ploginfo("Loading ladder...");
		if (pfs_fat0.search("ladder", &args)) {
			pfs_fat0.readfl(&filhan, Slice64{ 0,filhan.size }, 0x8000_addr);
		}
		else plogerro("No ladder for x64l");
	}
	if (!support_ia32e) ELF32_LoadExecFromMemory(kernel_addr, (void**)&entry_kernel);
	else ELF64_LoadExecFromMemory(kernel_addr, (void**)&entry_kernel);
	printlog(_LOG_INFO, "Transfer to Kernel at 0x%[32H]", entry_kernel);

	if (!entry_kernel) {
		printlog(_LOG_WARN, "Kernel not found");
		return;
	}

	// (noreturn) switch to IA-32e or not
	if (support_ia32e) {
		// Make Temp Paging
		Letvar(paging, uint64*, paging_addr);
		paging[0x800 / sizeof(uint64)] = paging[0] = _IMM(paging_addr) + 0x1007;
		paging[0x1000 / sizeof(uint64)] = _IMM(paging_addr) + 0x2007;
		for0(i, 6) paging[0x2000 / sizeof(uint64) + i] = 0x200000 * i + 0x83;
		B32_LoadMod64();
		_ASM("HLT");
	}
	else B32_LoadKer32();
}

_sign_entry() {
	__asm("movl $0x2800000, %esp");
	body();
}

PartitionSlice Harddisk_PATA::getSlice(stduint dev) {
	return GetPartitionSlice(*(HD_Info*)hdinfo_addr, dev);
}

// to be thin, redefine to avoid including unisym's version:
stduint FilesysFAT::writfl(void* fil_handler, Slice64 file_slice, const byte* sors) { return nil; }
bool FilesysFAT::remove(rostr pathname) { return false; }
FilesysDirectoryRemoveResult FilesysFAT::rmdir(rostr pathname, void* handler) { return FilesysDirectoryRemoveResult::Unsupported; }
// The loader has no mutation backend or directory inspection workspace.
FilesysDirectoryState FilesysFAT::CheckDirectoryContents(void* handler, byte* sector, FAT_TableScratch* fat_cache) { return FilesysDirectoryState::Unsupported; }
bool FilesysFAT::create(rostr fullpath, stduint flags, FilesysCreateParameter& parameter) { return false; }
bool FilesysFAT::truncate(void* fil_handler, uint64 size) { return false; }
bool FilesysFAT::rename(rostr src_path, rostr dst_path, FilesysRenameParameter& parameter) { return false; }

void* operator new[](size_t size) { return 0; }
void* operator new(size_t, const std::nothrow_t&) noexcept { return nullptr; }
void* operator new[](size_t, const std::nothrow_t&) noexcept { return nullptr; }
void operator delete(void* ptr, stduint size) noexcept {}
void operator delete[](void* p) noexcept {}
_ESYM_C void* calloc(size_t nmemb, size_t size) { return 0; }
_ESYM_C void free(void* p) {}
