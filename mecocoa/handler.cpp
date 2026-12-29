// ASCII g++ TAB4 LF
// AllAuthor: @dosconio, @ArinaMgk
// ModuTitle: Handler and Soft Timer
// Copyright: Dosconio Mecocoa, BSD 3-Clause License
#include "../include/mecocoa.hpp"
#include "../include/handler.hpp"
#include "../include/sysinfo.hpp"

#include <c/delay.h>
#include <cpp/Device/UART>
#include <c/driver/mouse.h>
#include <c/driver/timer.h>
#if (_MCCA & 0xFF00) == 0x8600
#include <cpp/ISO_IEC_STD/array>
#endif

#if _MCCA == 0x8664 && defined(_UEFI)
#include <cpp/Witch/TextChrome.hpp>
extern UefiData uefi_data;

extern "C" __attribute__((noreturn, no_stack_protector, target("general-regs-only")))
void x64_double_fault_emergency(const uint64* frame) {
	// No logging, allocation, locks, or calls into the normal exception path.
	const uint64 rip = frame[1]; // #DF always pushes an error code before RIP.
	const uint64 interrupted_rsp = frame[4];
	uint64 cr2;
	__asm__ volatile("mov %%cr2, %0" : "=r"(cr2));
	const auto& gop = uefi_data.frame_buffer_config;
	stduint address = stduint(gop.frame_buffer);
	stduint length = stduint(gop.vertical_resolution) * gop.pixels_per_scan_line * 4;
	uint32 pitch = gop.pixels_per_scan_line * 4;
	uint32 width = gop.horizontal_resolution;
	uint32 height = gop.vertical_resolution;
	VideoDevice* const video = Consman::current_video_device;
	bool active_video = false;
	if (video) {
		const FramebufferInfo& fb = video->GetFramebuffer();
		if (fb.physical_range.address && fb.physical_range.length >= fb.pitch && fb.bpp == 32 &&
			fb.pitch >= 4 && !(fb.pitch & 3) && fb.screen_size.x && fb.screen_size.y &&
			fb.screen_size.x <= fb.pitch / 4) {
			address = fb.physical_range.address;
			length = fb.physical_range.length;
			pitch = fb.pitch;
			width = fb.screen_size.x;
			height = fb.screen_size.y;
			active_video = true;
		}
	}
	if (address && pitch && !(pitch & 3) && width && height) {
		const uint32 pixels_per_line = pitch / 4;
		if (width > pixels_per_line) width = pixels_per_line;
		if (height > length / pitch) height = uint32(length / pitch);
		if (height > 112) height = 112;
		volatile uint32* const pixels = reinterpret_cast<volatile uint32*>(address);
		for (unsigned y = 0; y < height; ++y) {
			for (unsigned x = 0; x < width; ++x)
				pixels[static_cast<stduint>(y) * pixels_per_line + x] = 0x00FF00FFu;
		}
		uni::BitmapFontEngine font(1);
		uni::Color* const screen = reinterpret_cast<uni::Color*>(address);
		const uni::Color white(0x00FFFFFFu);
		const uni::Color transparent;
		if (width >= 32 && height >= 24) {
			font.DrawChar(screen, pixels_per_line, 16, 8, 'D', white, transparent);
			font.DrawChar(screen, pixels_per_line, 24, 8, 'F', white, transparent);
		}
		if (width >= 144 && height >= 56) {
			static constexpr char hex_digits[] = "0123456789ABCDEF";
			for (unsigned digit = 0; digit < 16; ++digit) {
				const unsigned nibble = static_cast<unsigned>((rip >> ((15 - digit) * 4)) & 15);
				font.DrawChar(screen, pixels_per_line, 16 + digit * 8, 40,
					hex_digits[nibble], white, transparent);
			}
			if (height >= 104) {
				const uint64 values[] = { interrupted_rsp, cr2 };
				for (unsigned row = 0; row < 2; ++row) {
					const unsigned y = 64 + row * 24;
					font.DrawChar(screen, pixels_per_line, 0, y,
						row ? 'C' : 'S', white, transparent);
					for (unsigned digit = 0; digit < 16; ++digit) {
						const unsigned nibble = static_cast<unsigned>((values[row] >> ((15 - digit) * 4)) & 15);
						font.DrawChar(screen, pixels_per_line, 16 + digit * 8, y,
							hex_digits[nibble], white, transparent);
					}
				}
			}
		}
		__asm__ volatile("sfence" ::: "memory");
		if (active_video) {
			video->Flush(Rectangle(Point(0, 0), Size2(width, height), Color::Black));
		}
	}
	for (;;) {
		__asm__ volatile("cli");
		__asm__ volatile("hlt");
	}
}

/*
static __attribute__((noreturn, noinline, no_stack_protector, target("general-regs-only")))
void TriggerDoubleFaultForTest() {
	__asm__ volatile(
		"cli\n\t"
		"movabs $0x0000800000001000, %%rax\n\t"
		"mov %%rax, %%rsp\n\t"
		"mov (%%rsp), %%rax\n\t"
		"ud2"
		::: "rax", "memory");
	__builtin_unreachable();
}
*/

#endif

#if _MCCA == 0x8632
extern "C" volatile uint32 ap_ring3_iret_guard_hits;
extern "C" volatile uint32 ap_ring3_iret_last_lapicid;
extern "C" volatile uint32 ap_ring3_iret_last_coreid;
#endif

#if _MCCA == 0x8664 && defined(_UEFI)
InterruptControl IC = { nil };
#elif (_MCCA & 0xFF00) == 0x8600
InterruptControl IC = { mglb(0x800) };
#elif (_MCCA & 0xFF00) == 0x1000
_ESYM_C Handler_t trap_vector[];
InterruptControl IC = { _IMM(trap_vector) };
#elif defined(_ARCH_ARM_ProfileM)
_ESYM_C Handler_t __Vectors[];
InterruptControl IC = { _IMM(__Vectors) };
#elif defined(_ARCH_ARM_ProfileA)
InterruptControl IC(0);
#endif

// Unified interrupt handler array
Handler_t interrupt_handlers[256] = { nullptr };
using InterruptVectorHandler = void (*)(stduint vector);
InterruptVectorHandler interrupt_vector_handlers[256] = { nullptr };

#include <c/ISO_IEC_STD/signal.h>
extern "C" void check_and_deliver_signals(void* context);

#if (_MCCA & 0xFF00) == 0x8600

#if CONFIG_ENABLE_MMU && (_MCCA == 0x8632 || (_MCCA == 0x8664 && defined(_UEFI)))
#if _MCCA == 0x8632
extern "C" void Handint_Common_Stub();
#else
extern "C" void Handint_Common_Stub_64();
#endif

namespace {
	constexpr stduint InterruptEntrySize = 16;
	using InterruptEntryPage = uni::Array<uni::Array<uint8, InterruptEntrySize>, 256>;
	static_assert(sizeof(InterruptEntryPage) == PAGE_SIZE);
	alignas(PAGE_SIZE) static InterruptEntryPage interrupt_entries
		__attribute__((section(".bss.irq_entries")));
	stduint interrupt_entries_base;

	stduint InterruptEntryMappingAddress(stduint base) {
		#if _MCCA == 0x8664
		// Use the same 48-bit address as the initial kernel mapping plan.
		return base & 0x0000FFFFFFFFFFFFull;
		#else
		return base;
		#endif
	}

	bool IsGeneratedInterruptVector(uint8 vector) {
		using namespace Handler;
		return vector == IommuFaultVector ||
			(vector >= Ring1VectorBase &&
			vector < Ring1VectorBase + Ring1LegacyVectorCount) ||
			(vector >= Ring1ExtendedVectorBase &&
			vector < Ring1ExtendedVectorBase + Ring1VectorCount - Ring1LegacyVectorCount) ||
			(vector >= DeviceMessageVectorBase && vector < DeviceMessageVectorBase + DeviceMessageVectorCount);
	}

	bool MapInterruptEntryPage(uni::Paging& paging, stduint address) {
		return Memory::MapPages(paging, address, _IMM(&interrupt_entries), PAGE_SIZE,
			PAGESIZE_4KB, PGPROP_present | PGTYPE_writeback | PGOPTS_omit_warnings);
	}
}
#endif

static void GenerateInterruptEntries() {
	#if CONFIG_ENABLE_MMU && (_MCCA == 0x8632 || (_MCCA == 0x8664 && defined(_UEFI)))
	if (interrupt_entries_base) return;
	const stduint physical = _IMM(&interrupt_entries);
	#if _MCCA == 0x8632
	// The flap32 process page tables map the first 64 MiB in the kernel window.
	if (physical >= 0x04000000u) return;
	const stduint target = mglb(Handint_Common_Stub);
	#else
	// The uefi64 process kernel window ends two MiB below the end of its first GiB.
	if (physical >= 0x3FE00000u) return;
	const stduint target = mglb(Handint_Common_Stub_64);
	#endif
	const stduint base = mglb(physical);
	auto* entries = reinterpret_cast<InterruptEntryPage*>(base);
	for (stduint vector = 0; vector < entries->size(); ++vector) {
		if (!IsGeneratedInterruptVector(uint8(vector))) continue;
		auto& entry = (*entries)[vector];
		const stduint next = base + vector * InterruptEntrySize + 12;
		const uint32 displacement = uint32(target - next);
		#if _MCCA == 0x8664
		// Intel SDM, JMP rel32: the displacement is sign-extended in 64-bit mode.
		if (next + stduint(int32(displacement)) != target) return;
		#endif
		entry.fill(0xCC);
		entry[0] = 0x6A;
		entry[1] = 0; // push dummy error code
		entry[2] = 0x68;
		entry[3] = uint8(vector); // push imm32 to preserve vectors above 0x7F
		entry[4] = entry[5] = entry[6] = 0;
		entry[7] = 0xE9;
		for0(i, 4) entry[8 + i] = uint8(displacement >> (8 * i));
	}

	// Seal both boot aliases before publishing entries to the IDT or starting APs.
	if (!MapInterruptEntryPage(kernel_paging, physical) ||
		!MapInterruptEntryPage(kernel_paging, InterruptEntryMappingAddress(base))) {
		plogwarn("[IRQ] Cannot protect generated entry page; using static entries");
		return;
	}
	RefreshVirtualAddress(physical);
	RefreshVirtualAddress(base);
	// Intel SDM, Handling Self- and Cross-Modifying Code.
	unsigned a, b, c, d;
	_IO_CPUID(0, 0, &a, &b, &c, &d);
	interrupt_entries_base = base;
	plogtrac("[IRQ] Generated device interrupt entries");
	#endif
}

stduint Handler::GeneratedEntry(uint8 vector) {
	#if CONFIG_ENABLE_MMU && (_MCCA == 0x8632 || (_MCCA == 0x8664 && defined(_UEFI)))
	if (interrupt_entries_base && IsGeneratedInterruptVector(vector))
		return interrupt_entries_base + stduint(vector) * InterruptEntrySize;
	#else
	(void)vector;
	#endif
	return 0;
}

#if CONFIG_ENABLE_MMU
bool Handler::MapEntries(uni::Paging& paging) {
	#if _MCCA == 0x8632 || (_MCCA == 0x8664 && defined(_UEFI))
	if (!interrupt_entries_base) return true;
	return MapInterruptEntryPage(paging, InterruptEntryMappingAddress(interrupt_entries_base));
	#else
	(void)paging;
	return true;
	#endif
}
#endif

namespace {
	enum class InterruptVectorState : uint8 { Reserved = 0, Free, Bound, Releasing };
	static uni::Array<InterruptVectorState, 256> interrupt_vectors __attribute__((section(".bss"))){};
	static_assert(sizeof(interrupt_vectors) == 256);
	static uni::Atomic<uint32> releasing_irq_vectors{0};
}

void Handler::InitializeEntries() {
	GenerateInterruptEntries();
	for0(i, Ring1LegacyVectorCount)
		interrupt_vectors[Ring1VectorBase + i] = InterruptVectorState::Free;
	for0(i, Ring1VectorCount - Ring1LegacyVectorCount) {
		const uint8 vector = uint8(Ring1ExtendedVectorBase + i);
		#if _MCCA == 0x8632
		if (!GeneratedEntry(vector)) continue;
		#endif
		interrupt_vectors[vector] = InterruptVectorState::Free;
	}
	for0(i, DeviceMessageVectorCount)
		interrupt_vectors[DeviceMessageVectorBase + i] = InterruptVectorState::Free;
}

uint8 Handler::AllocateVectors(uint8 first, uint8 length, uint8 count) {
	if (!count || uint16(first) + length > interrupt_vectors.size()) return 0;
	uint8 run = 0;
	for (uint16 i = first; i < uint16(first) + length; ++i) {
		if (interrupt_vectors[i] != InterruptVectorState::Free) run = 0;
		else if (++run == count) {
			const uint8 start = uint8(i + 1 - count);
			for0(slot, count) interrupt_vectors[start + slot] = InterruptVectorState::Bound;
			return start;
		}
	}
	return 0;
}

void Handler::InstallDispatch(uint8 vector, stduint entry, void (*handler)(stduint)) {
	if (entry) {
		#if _MCCA == 0x8664
		IC[vector].setModeRupt(entry, SegCo64);
		#else
		IC[vector].setRange(entry, SegCo32);
		#endif
	}
	interrupt_vector_handlers[vector] = handler;
}

void Handler::BeginVectorRelease(uint8 vector) {
	if (interrupt_vectors[vector] != InterruptVectorState::Bound) return;
	interrupt_vectors[vector] = InterruptVectorState::Releasing;
	releasing_irq_vectors.fetch_add(1, uni::MemoryOrder_Relaxed);
}

void Handler::FinishVectorRelease(uint8 vector, bool reusable) {
	if (interrupt_vectors[vector] == InterruptVectorState::Releasing)
		releasing_irq_vectors.fetch_sub(1, uni::MemoryOrder_Relaxed);
	else if (interrupt_vectors[vector] != InterruptVectorState::Bound) return;
	interrupt_vectors[vector] = reusable ? InterruptVectorState::Free : InterruptVectorState::Reserved;
}

bool Handler::IsVectorDrained(uint8 vector, uint32 lapic_id) {
	if (GetCurrentLapicId() != lapic_id) return false;
	// Intel SDM, Local APIC: inspect both pending and in-service bits on the destination CPU.
	const uint32 offset = uint32(vector / 32u) * 0x10u;
	const uint32 mask = 1u << (vector % 32u);
	return !((IC.ReadLAPIC(0x100u + offset) | IC.ReadLAPIC(0x200u + offset)) & mask);
}

bool Handler::HasReleasingVectors() {
	return releasing_irq_vectors.load(uni::MemoryOrder_Relaxed) != 0;
}

extern "C" void exception_handler(HardwareInterruptFrame* frame);

// Unified interrupt dispatcher called from assembly stubs
extern "C" void interrupt_dispatcher(HardwareInterruptFrame* frame) {
	#if _MCCA == 0x8632
	HardwareInterruptFrame frame_copy = *frame;
	HardwareInterruptFrame* active_frame = &frame_copy;
	#else
	HardwareInterruptFrame* active_frame = frame;
	#endif
	#if CONFIG_DEBUG_CPUSUSAGE
	Sysinfo::CpuInterruptGuard cpu_interrupt(active_frame->interrupt_id >= 0x20);
	#endif
	#if CONFIG_DEBUG_STACKSIZE
	if ((active_frame->hw_cs & 3) != 0) {
		if (auto th = Taskman::CurrentTB()) {
			#if _MCCA == 0x8632
			th->ObserveStackPointer(active_frame->hw_esp, true);
			#else
			th->ObserveStackPointer(active_frame->hw_rsp, true);
			#endif
		}
	}
	#endif
	stduint irq_id = active_frame->interrupt_id;
	if (irq_id < 0x20) {
		exception_handler(active_frame);
	}
	else {
		if (irq_id < 256 && interrupt_vector_handlers[irq_id]) {
			interrupt_vector_handlers[irq_id](irq_id);
		}
		else if (irq_id < 256 && interrupt_handlers[irq_id]) {
			interrupt_handlers[irq_id]();
		}
		if (irq_id < 256)
			Devs::x86_complete_ioapic_interrupt(uint8(irq_id));
		Devs::ReapInterruptVectors();
	}

	// Check for pending signals if returning to user mode (Ring > 0)
	if ((active_frame->hw_cs & 3) != 0) { // returning to Ring > 0
		check_and_deliver_signals(active_frame);
	}
	#if _MCCA == 0x8632
	auto resume_th = Taskman::CurrentTB();
	const stduint resume_cpu_id = resume_th ? resume_th->processor_id : Taskman::getID();
	if (resume_cpu_id < PCU_CORES_MAX) {
		active_frame->percore_ptr = _IMM(Taskman::PCU_CORES_PERCORE[resume_cpu_id]);
	}
	*frame = frame_copy;
	#endif
}
#elif (_MCCA & 0xFF00) == 0x1000

// Unified interrupt dispatcher called from assembly stubs
extern "C" void interrupt_dispatcher(stduint irq_id, NormalTaskContext* cxt) {
	if (irq_id < 256 && interrupt_vector_handlers[irq_id]) {
		interrupt_vector_handlers[irq_id](irq_id);
	}
	else if (irq_id < 256 && interrupt_handlers[irq_id]) {
		interrupt_handlers[irq_id]();
	}
	
	// Check for pending signals if returning to user mode (Ring > 0)
	if (cxt) {
		if ((cxt->mstatus & (3 << 11)) == 0) { // MPP == 0 (User mode)
			check_and_deliver_signals(cxt);
		}
	}
}
#elif defined(_ARCH_ARM_ProfileA) && __BITS__ == 32

extern "C" bool interrupt_dispatcher(stduint irq_id) {
	if (irq_id >= 256) return false;
	#if CONFIG_DEBUG_CPUSUSAGE
	Sysinfo::CpuInterruptGuard cpu_interrupt;
	#endif
	const stduint previous_tick = Systime::GetTick();
	if (interrupt_vector_handlers[irq_id]) {
		interrupt_vector_handlers[irq_id](irq_id);
	}
	else if (interrupt_handlers[irq_id]) {
		interrupt_handlers[irq_id]();
	}
	return Systime::GetTick() != previous_tick;
}
#elif defined(_ARCH_ARM_ProfileM)

// ARM: every IRQ shares one weak vector entry (startup.S), so dispatch by the exception number
_ESYM_C void _default_report(stduint lr, stduint ipsr);
_ESYM_C void SvcSyscallTrampoline();
_ESYM_C stduint* _arm_frame(stduint lr, stduint sp);
_ESYM_C stduint _svc_return_to_user(stduint result, stduint psp);

// The return value is the EXC_RETURN the vector shim must use.
extern "C" stduint interrupt_dispatcher(stduint lr, stduint ipsr) {
	const stduint exc_no = ipsr & 0x1FF;
	#if CONFIG_DEBUG_CPUSUSAGE
	Sysinfo::CpuInterruptGuard cpu_interrupt(exc_no >= 16);
	#endif
	if (exc_no == 11) {// SVCall: the caller r0..r3 hold the call id and its arguments
		stduint primask = 0;
		_ASM volatile("mrs %0, primask" : "=r"(primask));
		_ASM volatile("cpsid i");// the frame must be rewritten in one go: a suspended handler cannot return to a thread
		if (!(lr & 0x4)) {// a handler-mode SVC keeps its frame on the MSP, which is not supported
			_ASM volatile("msr primask, %0" :: "r"(primask));
			_default_report(lr, ipsr);
			return lr;
		}
		stduint psp = 0;
		_ASM volatile("mrs %0, psp" : "=r"(psp));
		stduint* frame = (stduint*)psp;// with ASPEN off the hardware stacks the plain 8-word frame
		if (frame[0] == ~_IMM0) {// the trampoline asks for the return to its caller, frame[1] holds the result
			_ASM volatile("msr primask, %0" :: "r"(primask));
			return _svc_return_to_user(frame[1], psp);
		}
		stduint ctl = 0;
		_ASM volatile("mrs %0, control" : "=r"(ctl));
		ctl &= ~_IMM(1);// the syscall body runs privileged, _svc_return_to_user restores the caller level
		_ASM volatile("msr control, %0" :: "r"(ctl));
		_ASM volatile("isb");
		if (auto* tb = Taskman::CurrentTB()) {
			auto& c = tb->context;
			// the body reuses this memory as its stack, so keep the caller frame on the thread
			stduint* saved = (stduint*)((byte*)&c + offsetof(NormalTaskContext, SP_fiq));
			for0(i, 8) saved[i] = frame[i];
			c.SP_irq = (stduint)frame;// where it was, to rebuild the caller SP
			c.LR_irq = 0;// the frame is always the plain one here
		}
		frame[6] = _IMM(SvcSyscallTrampoline) | 1;
		_ASM volatile("msr primask, %0" :: "r"(primask));
		return lr;
	}
	if (exc_no >= 16) {// 16 and above are the NVIC lines, the IRQ id is the line number
		const stduint irq_id = exc_no - 16;
		if (irq_id < 256 && interrupt_vector_handlers[irq_id]) {
			interrupt_vector_handlers[irq_id](irq_id);
			return lr;
		}
		if (irq_id < 256 && interrupt_handlers[irq_id]) {
			interrupt_handlers[irq_id]();
			return lr;
		}
	}
	_default_report(lr, ipsr);// nothing registered: report it instead of spinning silently
	return lr;
}
#endif

// Register a handler for a specific interrupt ID
extern "C" void register_interrupt_handler(stduint irq_id, Handler_t handler) {
	if (irq_id < 256) {
		interrupt_handlers[irq_id] = handler;
	}
}

extern "C" void register_interrupt_vector_handler(stduint irq_id, InterruptVectorHandler handler) {
	if (irq_id < 256) {
		interrupt_vector_handlers[irq_id] = handler;
	}
}



#if _MCCA == 0x8664 && defined(_UEFI) && CONFIG_ENABLE_USB && CONFIG_ENABLE_USB_XHCI

__attribute__((target("general-regs-only"), optimize("O0")))
void Handint_XHCI() {
	if (Devsman::AcknowledgeXHCIInterrupt()) device_interrupt_proc(IRQ_xHCI);
	IC.SendEOI(IRQ_xHCI);
}

#endif



#if _MCCA == 0x8664 && defined(_UEFI)

void delay001ms(void) {
	_TODO
}
#endif

// ---- ---- ---- ---- EXCEPTION ---- ---- ---- ---- //

#if (_MCCA & 0xFF00) == 0x8600
static rostr ExceptionDescription[] = {
	"#DE Divide Error",
	"#DB Step",
	"#NMI",
	"#BP Breakpoint",
	"#OF Overflow",
	"#BR BOUND Range Exceeded",
	"#UD Invalid Opcode",
	"#NM Device Not Available",
	"#DF Double Fault",
	"#   Cooperative Processor Segment Overrun",
	"#TS Invalid TSS",
	"#NP Segment Not Present",
	"#SS Stack-Segment Fault",
	"#GP General Protection",
	"#PF Page Fault",
	"#   (Intel reserved)",
	// 0x10
	"#MF x87 FPU Floating-Point Error",
	"#AC Alignment Check",
	"#MC Machine-Check",
	"#XM SIMD Floating-Point Exception"
};
#endif

#if _MCCA == 0x8632
static inline bool FrameFromUser(const HardwareInterruptFrame* frame) {
	return (frame->hw_cs & 3) != 0;
}

static inline stduint FrameSavedEsp(const HardwareInterruptFrame* frame) {
	return frame->hw_esp;
}

static inline stduint FrameSavedSs(const HardwareInterruptFrame* frame) {
	return frame->hw_ss;
}

static stduint CopyUserBytesMapped(byte* dst, stduint usr_addr, stduint max_len, ProcessBlock* pb) {
	if (!dst || !usr_addr || !max_len || !pb) return 0;
	stduint copied = 0;
	while (copied < max_len) {
		const stduint addr = usr_addr + copied;
		if ((addr & ~_IMM(0xFFF)) != (usr_addr & ~_IMM(0xFFF))) break;
		if (_IMM(pb->paging[addr]) == ~_IMM0) break;
		dst[copied] = *(byte*)addr;
		copied++;
	}
	return copied;
}

static void LogUserExceptionContext(HardwareInterruptFrame* frame, stduint iden, stduint para) {
	ThreadBlock* const crt = Taskman::CurrentTB();
	ProcessBlock* const pb = crt ? crt->parent_process : nullptr;
	byte code_bytes[16] = {};
	stduint stack_words[4] = {};
	const stduint code_count = CopyUserBytesMapped(code_bytes, frame->hw_eip, sizeof(code_bytes), pb);
	const stduint stack_count = CopyUserBytesMapped((byte*)stack_words, FrameSavedEsp(frame), sizeof(stack_words), pb);
	String num_str((const char*)0);
	if (iden >= numsof(ExceptionDescription)) num_str.Format("%u", iden);
	plogwarn("User %s (para %[x]) on CPU%u, PID%u, TID%u ring=%u at EIP %[x], ESP %[x], "
		"CS %[x], SS %[x], EFLAGS %[x], CR3 %[x]",
		iden < numsof(ExceptionDescription) ? ExceptionDescription[iden] : num_str.reference(),
		para, Taskman::getID(),
		pb ? pb->pid : ~_IMM0, Taskman::CurrentTID(),
		pb ? pb->ring : ~_IMM0,
		frame->hw_eip, FrameSavedEsp(frame),
		frame->hw_cs, FrameSavedSs(frame), frame->hw_eflags, frame->cr3);
	plogwarn("\tregs: EAX %[x], EBX %[x], ECX %[x], EDX %[x], ESI %[x], EDI %[x], EBP %[x], "
		"DS %[x], ES %[x], FS %[x], GS %[x]",
		frame->pusha_eax, frame->pusha_ebx, frame->pusha_ecx, frame->pusha_edx,
		frame->pusha_esi, frame->pusha_edi, frame->pusha_ebp,
		frame->ds, frame->es, frame->fs, frame->gs);
	plogwarn("\tbytes(%u): %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x",
		code_count,
		code_bytes[0], code_bytes[1], code_bytes[2], code_bytes[3],
		code_bytes[4], code_bytes[5], code_bytes[6], code_bytes[7],
		code_bytes[8], code_bytes[9], code_bytes[10], code_bytes[11],
		code_bytes[12], code_bytes[13], code_bytes[14], code_bytes[15]);
	plogwarn("User exception stack(%u): %[x] %[x] %[x] %[x]",
		stack_count, stack_words[0], stack_words[1], stack_words[2], stack_words[3]);
}

static void LogSelectorFaultContext(rostr name, HardwareInterruptFrame* frame, stduint para) {
	const stduint cpu = Taskman::getID();
	const stduint tid = Taskman::CurrentTID();
	ThreadBlock* const crt = Taskman::CurrentTB();
	PERCORE* const percore = (cpu < PCU_CORES_MAX) ? Taskman::PCU_CORES_PERCORE[cpu] : nullptr;
	ThreadBlock* const swout = (cpu < PCU_CORES_MAX) ? Taskman::switching_out_threads(cpu) : nullptr;
	const stduint kstack_lo = (crt && crt->stack_levladdr) ? _IMM(crt->stack_levladdr) : 0;
	const stduint kstack_hi = (crt && crt->stack_levladdr && crt->stack_size) ? kstack_lo + crt->stack_size : 0;
	const bool eip_in_kstack = kstack_lo && frame->hw_eip >= kstack_lo && frame->hw_eip < kstack_hi;
	const bool esp_in_kstack = kstack_lo && FrameSavedEsp(frame) >= kstack_lo && FrameSavedEsp(frame) < kstack_hi;
	const stduint sel_index = para >> 3;
	const stduint sel_ti = (para >> 2) & 0x1;
	const stduint sel_idt = (para >> 1) & 0x1;
	const stduint sel_ext = para & 0x1;
	const byte* code = reinterpret_cast<const byte*>(frame->hw_eip);

	//{}TEMP fxrstor
	if (code[0] == 0x0Fu && code[1] == 0xAEu) {
		const stduint ctx_addr = frame->pusha_eax;
		const stduint fx_addr = ctx_addr + 0x60u;
		ThreadBlock* owner = nullptr;
		for (auto* nod = Taskman::thchain.Root(); nod; nod = nod->next) {
			auto* th = cast<ThreadBlock*>(nod->offs);
			if (th && _IMM(&th->context) == ctx_addr) {
				owner = th;
				break;
			}
		}
		if (owner) {
			const auto* fx = reinterpret_cast<const byte*>(fx_addr);
			plogwarn("[FXRSTOR_GP] ctx=%[x] fx=%[x] align=%u owner_tid=%u owner_pid=%u owner_state=%u owner_ring=%u "
				"fcw=%[x] mxcsr=%[x] mxcsr_mask=%[x] ctx_ip=%[x] ctx_sp=%[x] ctx_cs=%[x] ctx_ss=%[x] ctx_cr3=%[x]",
				ctx_addr, fx_addr, fx_addr & 0xFu,
				owner->tid,
				owner->parent_process ? owner->parent_process->pid : ~_IMM0,
				_IMM(owner->state),
				owner->parent_process ? owner->parent_process->ring : ~_IMM0,
				treat<uint16>(fx + 0),
				treat<uint32>(fx + 24),
				treat<uint32>(fx + 28),
				owner->context.IP, owner->context.SP, owner->context.CS, owner->context.SS, owner->context.CR3);
		}
		else {
			plogwarn("[FXRSTOR_GP] ctx=%[x] fx=%[x] align=%u owner_tid=(none)",
				ctx_addr, fx_addr, fx_addr & 0xFu);
		}
	}

	printlog(_LOG_FATAL,
		"%s with 0x%[x] on CPU%u, TID%u at EIP=0x%[x] ESP=0x%[x] CS=0x%[x] SS=0x%[x] "
		"DS=0x%[x] ES=0x%[x] FS=0x%[x] GS=0x%[x] CR3=0x%[x] "
		"(idx=0x%[x] %s %s ext=%u) [R3SCR] hits=%u lapic=%u core=%u",
		name, para, cpu, tid, frame->hw_eip, FrameSavedEsp(frame), frame->hw_cs, FrameSavedSs(frame),
		frame->ds, frame->es, frame->fs, frame->gs, frame->cr3,
		sel_index, sel_idt ? "IDT" : (sel_ti ? "LDT" : "GDT"), sel_idt ? "vector" : "selector", sel_ext,
		ap_ring3_iret_guard_hits, ap_ring3_iret_last_lapicid, ap_ring3_iret_last_coreid);
	printlog(_LOG_FATAL,
		"[PANIC_CTX] crt=%p pid=%u tid=%u state=%u ring=%u kstack=[0x%[x],0x%[x]) size=0x%[x] "
		"eip_in_kstack=%u esp_in_kstack=%u ctx_ip=0x%[x] ctx_sp=0x%[x] ctx_cr3=0x%[x]",
		crt, crt && crt->parent_process ? crt->parent_process->pid : 0, tid,
		crt ? _IMM(crt->state) : ~_IMM0, crt && crt->parent_process ? crt->parent_process->ring : 0,
		kstack_lo, kstack_hi, crt ? crt->stack_size : 0,
		eip_in_kstack, esp_in_kstack,
		crt ? crt->context.IP : 0, crt ? crt->context.SP : 0, crt ? crt->context.CR3 : 0);
	printlog(_LOG_FATAL,
		"[PANIC_CPU] percore=%p cur=%p cur_tid=%u swout=%p swout_tid=%u kstack_top=%p tss_esp0=%p user_cr3=%p",
		percore,
		percore ? percore->current_thread : nullptr,
		percore && percore->current_thread ? percore->current_thread->tid : ~_IMM0,
		swout,
		swout ? swout->tid : ~_IMM0,
		percore ? percore->kernel_stack : 0,
		percore ? percore->tss.ESP0 : 0,
		percore ? percore->user_cr3 : 0);
	{
		const byte* code = reinterpret_cast<const byte*>(frame->hw_eip);
		printlog(_LOG_FATAL,
			"[FAULT_REGS] EAX=0x%[x] EBX=0x%[x] ECX=0x%[x] EDX=0x%[x] ESI=0x%[x] EDI=0x%[x] EBP=0x%[x] EFLAGS=0x%[x]",
			frame->pusha_eax, frame->pusha_ebx, frame->pusha_ecx, frame->pusha_edx,
			frame->pusha_esi, frame->pusha_edi, frame->pusha_ebp, frame->hw_eflags);
		printlog(_LOG_FATAL,
			"[FAULT_BYTES] %02x %02x %02x %02x %02x %02x %02x %02x",
			code[0], code[1], code[2], code[3], code[4], code[5], code[6], code[7]);
		printlog(_LOG_FATAL,
			"[R3SCR] hits=%u lapic=%u core=%u",
			ap_ring3_iret_guard_hits, ap_ring3_iret_last_lapicid, ap_ring3_iret_last_coreid);
	}
}
#endif


#if (_MCCA & 0xFF00) == 0x8600
_ESYM_C
__attribute__((target("general-regs-only"), optimize("O0")))
bool exception_handler_user(HardwareInterruptFrame* frame, stduint iden, stduint para) {
	if (iden != ERQ_Page_Fault) {
		#if _MCCA == 0x8664
		plogwarn("User exception %d (para %[x]) at RIP %[x], RSP %[x], CR2 %[x]", (int)iden, para, frame->hw_rip, frame->hw_rsp, getCR2());
		#elif _MCCA == 0x8632
		LogUserExceptionContext(frame, iden, para);
		#else
		plogwarn("User exception %d (para %[x]) on CPU%u, TID%u at EIP %[x], ESP %[x], CR3 %[x]",
			(int)iden, para, Taskman::getID(), Taskman::CurrentTID(), frame->hw_eip, FrameSavedEsp(frame), frame->cr3);
		#endif
	}
	int sig = 0;
	switch (iden) {
	case ERQ_Divide_By_Zero:
		sig = SIGFPE;
		break;
	case ERQ_Step:
	case ERQ_Breakpoint:
		sig = SIGTRAP;
		break;
	case ERQ_Overflow:
	case ERQ_Bound:
	case ERQ_x0D: // General Protection (#GP) defined as ERQ_x0D in IBM.h
		sig = SIGSEGV;
		break;
	case ERQ_Page_Fault:
	{
		stduint fault_addr = getCR2();
		ThreadBlock* crt = Taskman::CurrentTB();
		ProcessBlock* pb = crt ? crt->parent_process : nullptr;
		VirtualMemoryAccess access = (para & 0x10) ?
			VirtualMemoryAccess::Execute : ((para & 0x02) ?
				VirtualMemoryAccess::Write : VirtualMemoryAccess::Read);
		VmaFaultCause cause = VmaFaultCause::None;
		bool handled = pb && pb->ResolveVmaFault(fault_addr, access,
			para & 0x01, &cause);
		if (handled) {
			return true; // Retry faulting instruction
		}
		if (pb) {
			#if _MCCA == 0x8632
			plogwarn("Page fault context: pid=%u eip=0x%[x] esp=0x%[x] cs=0x%[x] cr3=0x%[x] heap=[0x%[x],0x%[x]) vmas=%u",
				pb->pid, frame->hw_eip, FrameSavedEsp(frame), frame->hw_cs, frame->cr3,
				pb->heapbtm, pb->heaptop, pb->vmas.Count());
			#else
			plogwarn("Page fault context");
			#endif
			for (stduint i = 0; i < pb->vmas.Count() && i < 6; i++) {
				const auto& vma = pb->vmas[i];
				plogwarn("  vma[%u] [0x%[x],0x%[x]) flags=0x%[x] type=%u",
					i, vma.vm_start, vma.vm_end, vma.vm_flags, (stduint)vma.vm_type);
			}
		}
		sig = cause == VmaFaultCause::FileEnd ? SIGBUS : SIGSEGV;
		plogwarn("%s: process %u accessed address 0x%[x]", sig == SIGBUS ? "Bus error" : "Segmentation fault",
			pb ? pb->pid : 0, fault_addr);
	}
	break;
	case ERQ_Invalid_Opcode:
		sig = SIGILL;
		break;
	default:
		sig = SIGILL; // Fallback signal for unknown exceptions
		break;
	}

	if (sig != 0) {
		ThreadBlock* crt = Taskman::CurrentTB();
		if (crt) {
			// Mark signal as pending directly in Ring 0 exception handler
			sigaddset(&crt->pending_signals, sig);
			return true; // Returns to dispatcher, which calls check_and_deliver_signals
		}
	}
	return false;
}

_ESYM_C
__attribute__((target("general-regs-only"), optimize("O0")))
void exception_handler(HardwareInterruptFrame* frame) {
	stduint iden = frame->interrupt_id;
	stduint para = frame->error_code;
	#if _MCCA == 0x8632
	stduint r15 = frame->cr3;
	#else
	stduint r15 = getCR3();
	#endif
	const bool have_para = (iden == 8 || (iden >= 10 && iden <= 14) || iden == 17 || iden == 21);

	// Check if exception comes from user space (Ring 3)
	bool is_user = (frame->hw_cs & 3) != 0;

	if (is_user && exception_handler_user(frame, iden, para)) return;

	dword tmp;
	if (iden >= 0x20)
		printlog(_LOG_FATAL, "#ELSE %x %x", iden, para);
	switch (iden) {
	case ERQ_Invalid_Opcode:// 6
	{
		// first #UD is for TEST
		static bool first_done = false;
		if (!first_done) {
			first_done = true;
			rostr test_page = (rostr)"[Mecocoa] Exception #UD Test OK!"; // "\xFF\x70[Mecocoa]\xFF\x27 Exception #UD Test OK!\xFF\x07";
			printlog(_LOG_GOOD, " %s", test_page);
			#if _MCCA == 0x8632
			frame->hw_eip += 2;
			#elif _MCCA == 0x8664
			frame->hw_rip += 2;
			#endif
		}
		else {
			#if _MCCA == 0x8632
			LogSelectorFaultContext(ExceptionDescription[iden], frame, para);
			#elif _MCCA == 0x8664
			printlog(_LOG_FATAL, " %s at RIP %[x], RSP %[x], CS %[x], CR2 %[x], TID %u",
				ExceptionDescription[iden], frame->hw_rip, frame->hw_rsp, frame->hw_cs, getCR2(), Taskman::CurrentTID());
			#else
			printlog(_LOG_FATAL, " %s", ExceptionDescription[iden]);// no-para
			#endif
			__asm("cli; hlt");
		}
		break;
	}

	case ERQ_Coprocessor_Not_Available:// 7
		// needed by jmp-TSS method
		if (!(getCR0() & 0b1110)) {
			printlog(_LOG_FATAL, " %s", ExceptionDescription[iden]);// no-para
		}
		EnableSSE();
		break;

	case ERQ_Page_Fault:// 14
		#if _MCCA == 0x8632
		printlog(_LOG_FATAL,
			"%s with 0x%[x], vaddr=0x%[x], TID%u, EIP=0x%[x], ESP=0x%[x], CS=0x%[x], CR3=0x%[x]\n\r\t %s%s%s%s "
			"[R3SCR] hits=%u lapic=%u core=%u",
			ExceptionDescription[iden], para, getCR2(), Taskman::CurrentTID(),
			frame->hw_eip, FrameSavedEsp(frame), frame->hw_cs, r15,
			para & 1 ? "Protected " : "Miss",
			para & 0b10 ? "Write " : "Read ",
			para & 0b100 ? "User " : "Kernel ",
			para & 0b1000 ? "RSVD " : " ",
			ap_ring3_iret_guard_hits, ap_ring3_iret_last_lapicid, ap_ring3_iret_last_coreid); // printlog will call halt machine
		#else
		printlog(_LOG_FATAL,
			"%s with 0x%[x], vaddr=0x%[x], TID%u, RIP=0x%[x], RSP=0x%[x], CS=0x%[x], CR3=0x%[x]\n\r\t %s%s%s%s",
			ExceptionDescription[iden], para, getCR2(), Taskman::CurrentTID(),
			frame->hw_rip, frame->hw_rsp, frame->hw_cs, r15,
			para & 1 ? "Protected " : "Miss",
			para & 0b10 ? "Write " : "Read ",
			para & 0b100 ? "User " : "Kernel ",
			para & 0b1000 ? "RSVD " : " "); // printlog will call halt machine
		#endif
		break;

	case ERQ_Invalid_TSS:// 10
	case ERQ_x0B:// 11 Segment Not Present
	case ERQ_x0C:// 12 Stack Fault
	case ERQ_x0D:// 13 General Protection
		#if _MCCA == 0x8632
		LogSelectorFaultContext(ExceptionDescription[iden], frame, para);
		#else
		printlog(_LOG_FATAL, have_para ? "%s with 0x%[32H]" : "%s",
			ExceptionDescription[iden], para);
		#endif
		__asm("cli; hlt");
		break;

	default:
		#if _MCCA == 0x8632
		LogSelectorFaultContext(ExceptionDescription[iden], frame, para);
		#else
		printlog(_LOG_FATAL, have_para ? "%s with 0x%[32H]" : "%s",
			ExceptionDescription[iden], para); // printlog will call halt machine
		#endif
		__asm("cli; hlt");
		break;
	}
}

// No dynamic core

#elif (_MCCA & 0xFF00) == 0x1000// RV

#define TIMER_INTERVAL (CLINT_TIMEBASE_FREQ / CONFIG_SysTickFreq)

uint64 last_schepoint;

void external_interrupt_handler();
void syscall_body(NormalTaskContext* cxt);

_ESYM_C
stduint trap_handler(stduint epc, stduint cause, NormalTaskContext* cxt)
{
	#if CONFIG_DEBUG_CPUSUSAGE
	Sysinfo::CpuInterruptGuard cpu_interrupt((cause & MCAUSE_MASK_INTERRUPT) != 0);
	#endif
	stduint return_pc = epc;
	stduint cause_code = cause & MCAUSE_MASK_ECODE;
	if (cause & MCAUSE_MASK_INTERRUPT) {
		/* Asynchronous trap - interrupt */
		switch (cause_code) {
		case 3:
			// ploginfo("software interruption!");
			clint.MSIP(getMHARTID(), MSIP_Type::AckRupt);
			Taskman::Schedule(true);
			break;
		case 7:
			// ploginfo("timer interruption!"); // timer_handler();
			last_schepoint += TIMER_INTERVAL;
			clint.Load(getMHARTID(), last_schepoint);
			Systime::OnTick();
			Taskman::Schedule();
			break;
		case 11:
			// ploginfo("external interruption!");
			external_interrupt_handler();
			break;
		default:
			plogwarn("Unknown async exception! Code = 0x%[x]", cause_code);
			break;
		}
	}
	else { // Synchronous trap - exception
		switch (cause_code) {
		case 12:
		case 13:
		case 15:
		{
			stduint fault_address;
			_ASM volatile("csrr %0, mtval" : "=r"(fault_address));
			ThreadBlock* thread = Taskman::CurrentTB();
			ProcessBlock* process = thread ? thread->parent_process : nullptr;
			VirtualMemoryAccess access = cause_code == 12 ?
				VirtualMemoryAccess::Execute : (cause_code == 15 ?
					VirtualMemoryAccess::Write : VirtualMemoryAccess::Read);
			if (process && process->ResolveVmaFault(fault_address, access,
				false)) break;
			plogerro("Page fault! Code = 0x%[x], address = 0x%[x]",
				cause_code, fault_address);
			while (1);
		}
		case 8:
			// ploginfo("System call from U-mode!");
			syscall_body(cxt);
			cxt->mepc += 4;
			return_pc += 4;
			break;
		default:
			plogerro("Sync exceptions! Code = 0x%[x]", cause_code);
			//return_pc += sizeof(stduint);// if skip the instruction which cause the exception
			// Test: *(int *)0x00000000 = 100; // #7 Store/AMO access fault
			// Test: a = *(int *)0x00000000;   // #5 Load access fault
			while (1);
		}
	}
	return return_pc;
}

void external_interrupt_handler()
{
	Request_t irq = InterruptControl::getLastRequest();
	if (irq == IRQ_UART0) {
		int ch;
		UART0 >> ch;
		SerialRiscvUART0().Receive((byte)ch);
	}
	else if (irq) {
		plogerro("not considered interrupt %d\n", irq);
	}
	if (irq) {
		InterruptControl::setLastRequest(irq);
	}
}



#elif defined(_MPU_STM32MP13)// Thumb

#pragma GCC push_options
#pragma GCC target("general-regs-only")

namespace {
	struct ExceptionFrame {
		uint32 r[13];
		uint32 exception_lr, saved_cpsr, exception_sp;
		uint32 source_sp, source_lr, handler_cpsr;
		uint32 dfsr, ifsr, dfar, ifar;
		uint32 sctlr, ttbr0, dacr, number, vbar, source_valid, ttbcr;
	};
	static_assert(sizeof(ExceptionFrame) == 120);
	static_assert(__builtin_offsetof(ExceptionFrame, exception_lr) == 52);
	static_assert(__builtin_offsetof(ExceptionFrame, number) == 104);
	static_assert(__builtin_offsetof(ExceptionFrame, ttbcr) == 116);
	bool exception_output_failed = false;

	// RM0475 USART_ISR.TXE_TXFNF: bypass software locks and bound each polling wait.
	bool ExceptionPut(char value) {
		if (exception_output_failed) return false;
		// UART4 hardware is inherited from the loader; the C++ object may not be constructed yet.
		constexpr stduint uart4_base = APB1_PERIPH_BASE + 0x10000;
		for (unsigned remaining = 1000000; remaining; --remaining) {
			if (uni::Reference(uart4_base + _IMM(uni::XARTReg::ISR)).bitof(7)) {
				uni::Reference(uart4_base + _IMM(uni::XARTReg::TDR)) = uint32(byte(value));
				return true;
			}
		}
		exception_output_failed = true;
		return false;
	}

	void ExceptionText(const char* text) {
		while (*text) if (!ExceptionPut(*text++)) return;
	}

	void ExceptionHex(const char* label, uint32 value) {
		ExceptionText(label);
		static constexpr char digits[] = "0123456789ABCDEF";
		for (int shift = 28; shift >= 0; shift -= 4)
			if (!ExceptionPut(digits[(value >> shift) & 15])) return;
	}
}

extern "C" [[noreturn]] __attribute__((no_stack_protector))
void exception_handler(const ExceptionFrame* frame) {
	exception_output_failed = false;
	const char* name = "Reserved";
	switch (frame->number) {
	case 1: name = "Undefined"; break;
	case 2: name = "SVC"; break;
	case 3: name = "PrefetchAbort"; break;
	case 4: name = "DataAbort"; break;
	case 7: name = "FIQ"; break;
	}
	ExceptionText("\r\n[EXC] ");
	ExceptionText(name);
	ExceptionHex(" vector=", frame->number);
	ExceptionText("\r\n");
	ExceptionHex("exception_lr=", frame->exception_lr);
	ExceptionHex(" SPSR=", frame->saved_cpsr);
	ExceptionHex(" handler_CPSR=", frame->handler_cpsr);
	ExceptionText("\r\n");
	// ARM ARM DDI 0406C: these PC hints apply to precise aborts, not asynchronous faults.
	if (frame->number == 3 || frame->number == 4) {
		ExceptionHex("pc_hint=", frame->exception_lr - (frame->number == 4 ? 8u : 4u));
		ExceptionText(" (precise abort only)\r\n");
	}
	for (unsigned i = 0; i < 13; ++i) {
		ExceptionPut('R');
		if (i >= 10) ExceptionPut('1');
		ExceptionPut(char('0' + i % 10));
		ExceptionHex("=", frame->r[i]);
		ExceptionText(i % 4 == 3 || i == 12 ? "\r\n" : " ");
	}
	ExceptionHex("source_SP=", frame->source_sp);
	ExceptionHex(" source_LR=", frame->source_lr);
	ExceptionHex(" source_valid=", frame->source_valid);
	ExceptionText(" (bit0=SP bit1=LR)\r\n");
	ExceptionHex("exception_SP=", frame->exception_sp);
	ExceptionHex(" frame=", uint32(_IMM(frame)));
	ExceptionText("\r\n");
	ExceptionHex("DFSR=", frame->dfsr);
	ExceptionHex(" DFAR=", frame->dfar);
	ExceptionHex(" IFSR=", frame->ifsr);
	ExceptionHex(" IFAR=", frame->ifar);
	ExceptionText("\r\n");
	ExceptionHex("SCTLR=", frame->sctlr);
	ExceptionHex(" TTBR0=", frame->ttbr0);
	ExceptionHex(" TTBCR=", frame->ttbcr);
	ExceptionHex(" DACR=", frame->dacr);
	ExceptionHex(" VBAR=", frame->vbar);
	ExceptionText("\r\n");
	erro("CPU exception");
	for (;;) HALT();
}

#if defined(_ARCH_ARM_ProfileA) && __BITS__ == 32
// Resolve a user DataAbort through the existing VMA/page-fault machinery.
extern "C" bool ResolveUserDataAbort(stduint address, stduint dfsr) {
	ThreadBlock* thread = Taskman::CurrentTB();
	ProcessBlock* process = thread ? thread->parent_process : nullptr;
	if (!process || process->ring != RING_U) return false;
	const auto access = (dfsr & (1u << 11))
		? VirtualMemoryAccess::Write : VirtualMemoryAccess::Read;
	VmaFaultCause cause = VmaFaultCause::None;
	// Let EnsureVmaPage replace inherited supervisor-only identity mappings.
	return process->ResolveVmaFault(address, access, false, &cause) != nullptr;
}

// Keep the existing fatal diagnostic format for an unresolved user abort.
extern "C" [[noreturn]] __attribute__((no_stack_protector))
void DataAbortFatal(const uint32* saved, uint32 address, uint32 dfsr,
	uint32 fault_pc) {
	ExceptionFrame frame{};
	for (unsigned i = 0; i < 13; ++i) frame.r[i] = saved[i];
	frame.exception_lr = fault_pc + 8;
	frame.saved_cpsr = saved[15];
	frame.dfsr = dfsr;
	frame.dfar = address;
	frame.number = 4;
	frame.source_valid = 0;
	_ASM volatile("mrs %0, cpsr" : "=r"(frame.handler_cpsr));
	_ASM volatile("mrc p15, 0, %0, c1, c0, 0" : "=r"(frame.sctlr));
	_ASM volatile("mrc p15, 0, %0, c2, c0, 0" : "=r"(frame.ttbr0));
	_ASM volatile("mrc p15, 0, %0, c2, c0, 2" : "=r"(frame.ttbcr));
	_ASM volatile("mrc p15, 0, %0, c3, c0, 0" : "=r"(frame.dacr));
	_ASM volatile("mrc p15, 0, %0, c12, c0, 0" : "=r"(frame.vbar));
	exception_handler(&frame);
}
#endif

#pragma GCC pop_options

_ESYM_C
void Default_Handler(void) {
	erro("");
}

// Internal References
_ESYM_C void Vectors(void) __attribute__((naked, section("RESET")));
_ESYM_C void Reset_Handler(void) __attribute__((naked, target("arm")));

// ExcRupt Handler
_ESYM_C void Undef_Handler(void);
_ESYM_C void SVC_Handler(void);
_ESYM_C void PAbt_Handler(void);
_ESYM_C void DAbt_Handler(void);
_ESYM_C void Rsvd_Handler(void);
_ESYM_C void IRQ_Entry(void);
_ESYM_C void FIQ_Handler(void);

_ESYM_C
void Vectors(void) {
	__asm__ volatile(
		".align 7                                         \n"
		"LDR    PC, =Reset_Handler                        \n"
		"LDR    PC, =Undef_Handler                        \n"
		"LDR    PC, =SVC_Handler                          \n"
		"LDR    PC, =PAbt_Handler                         \n"
		"LDR    PC, =DAbt_Handler                         \n"
		"LDR    PC, =Rsvd_Handler                         \n"
		"LDR    PC, =IRQ_Entry                            \n"
		"LDR    PC, =FIQ_Handler                          \n"
		);
}

#endif
