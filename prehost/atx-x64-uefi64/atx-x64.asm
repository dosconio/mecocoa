
[BITS 64]

%ifdef _UEFI
; Multiboot2 Specification 2.0, sections 3.1.10 and 3.1.12.
MB2_HEADER_MAGIC EQU 0xE85250D6

SECTION .multiboot2 progbits alloc
ALIGN 8
grub_header:
	DD MB2_HEADER_MAGIC
	DD 0
	DD grub_header_end - grub_header
	DD -(MB2_HEADER_MAGIC + grub_header_end - grub_header)

	DW 7
	DW 0
	DD 8

	DW 9
	DW 0
	DD 12
	DD _entry_grub
	ALIGN 8

	DW 5
	DW 0
	DD 20
	DD 0
	DD 0
	DD 32
	ALIGN 8

	DW 0
	DW 0
	DD 8
grub_header_end:

SECTION .data
GLOBAL grub_boot_magic, grub_boot_info
ALIGN 8
grub_boot_magic: DD 0
ALIGN 8
grub_boot_info: DQ 0

SECTION .text
%endif

EXTERN kernel_stack

EXTERN EnableSSE
EXTERN _ZN6Memory9clear_bssEv
EXTERN _preprocess
EXTERN grub_bootstrap

EXTERN mecocoa0
EXTERN PG_PUSH, PG_POP

GLOBAL _entry

%ifdef _UEFI
GLOBAL _entry_grub
_entry_grub:
	CMP EAX, 0x36D76289
	JNE .halt
	MOV [grub_boot_magic], EAX
	MOV [grub_boot_info], RBX
	MOV RSP, kernel_stack + 1024*1024
	CALL EnableSSE
	CALL _ZN6Memory9clear_bssEv
	CALL _preprocess
	CALL grub_bootstrap
.halt:
	CLI
	HLT
	JMP .halt
%endif

SegCo16 EQU 8*1
SegData EQU 8*3
SegCo32 EQU 8*4

_entry:
	CLI
%ifdef _UEFI
    MOV  RSP, kernel_stack + 1024*1024 ; RSP = 16N
    PUSH RDI                            ; 1st push: Save argument
    PUSH RDI                            ; 2nd push: Alignment dummy (keep RSP = 16N)
    CALL EnableSSE                      ; Inside: RSP = 16N - 8 (Correct)
    CALL _ZN6Memory9clear_bssEv         ; Inside: RSP = 16N - 8 (Correct)
    CALL _preprocess                    ; Inside: RSP = 16N - 8 (Correct)
    POP  RAX                            ; Remove dummy
    POP  RDI                            ; Restore argument
    CALL mecocoa0                        ; Inside: RSP = 16N - 8 (Correct)
    LUP: HLT
    JMP  LUP
%else
	MOV  RSP, 0x7FF0
	CALL EnableSSE
	CALL _ZN6Memory9clear_bssEv; Memory::clear_bss
	CALL _preprocess
	CALL mecocoa0
	LUP: HLT
	JMP  LUP
GLOBAL CallCo16
CallCo16:
	MOV WORD[0x500], DI
	SGDT [GDT_PTR]
	MOV  RAX, [GDT_PTR+2]
	MOV DWORD [RAX+SegData+4], 0x00CF9200; SegData
	MOV DWORD [RAX+SegCo16+4], 0x000F9A00; SegCo16
	MOV DWORD [RAX+SegCo32+4], 0x00CF9A00; SegCo32
	AND RAX, 0x3FFF_FFFF
	MOV [GDT_PTR+2], RAX
	LGDT [GDT_PTR]
	PUSH RCX
	PUSH RDX
	PUSH RBX
	PUSH RBP
	PUSH RSI
	PUSH RDI
	PUSH QWORD BackCo16
	; JUMP TO IA32-COMPATIBLE MODE
	PUSH SegCo32
	PUSH 0x8000
	O64 RETF; return to caller
BackCo16:
	MOV  RBX, [GDT_PTR+2]
	OR   RBX, 0xFFFFFFFF_C0000000
	MOV  [GDT_PTR+2], RBX
	LGDT [GDT_PTR]
	POP  RDI
	POP  RSI
	POP  RBP
	POP  RBX
	POP  RDX
	POP  RCX
	RET
HLT
GDT_PTR:
	DW 0
	DQ 0
%endif

GLOBAL setCSSS  ; void setCSSS(uint16 cs, uint16 ss);
setCSSS:
	PUSH RBP
	MOV  RBP, RSP
	MOV  SS, SI
	MOV  RAX, SetCSSS_NEXT
	PUSH RDI    ; CS
	PUSH RAX    ; RIP
	O64 RETF
	SetCSSS_NEXT:
		MOV RSP, RBP
		POP RBP
RET

GLOBAL setDSAll  ; void setDSAll(uint16 value);
setDSAll:
	MOV DS, DI
	MOV ES, DI
	MOV FS, DI
	MOV GS, DI
	RET

GLOBAL tryUD:
tryUD:
	UD2
	RET

%macro PUSHA64 0
	PUSH RAX
	PUSH RCX
	PUSH RDX
	PUSH RBX
	; PUSH RSP
	PUSH RBP
	PUSH RSI
	PUSH RDI
	PUSH R8
	PUSH R9
	PUSH R10
	PUSH R11
	PUSH R12
	PUSH R13
	PUSH R14
	PUSH R15
%endmacro
%macro POPA64 0
	POP  R15
	POP  R14
	POP  R13
	POP  R12
	POP  R11
	POP  R10
	POP  R9
	POP  R8
	POP  RDI
	POP  RSI
	POP  RBP
	; POP RSP
	POP  RBX
	POP  RDX
	POP  RCX
	POP  RAX
%endmacro

; SYSCALL convention: RCX=user_RIP, R11=user_RFLAGS, RSP=user_RSP (unchanged)
; Mecocoa ABI:  RAX=syscall#, RDI=p1, RSI=p2, RDX=p3
GLOBAL Handint_SYSCALL_Entry
EXTERN Handint_SYSCALL
EXTERN x64_syscall_ring1_cs
EXTERN x64_syscall_ring1_ss
ROOT_PAGING EQU 0xFFFFFFFFC0000508
TRANSITION_STACK_SIZE EQU 0x1000
TRANSITION_STACK_BASE EQU 0xFFFFFFFFFFFFF000
TRANSITION_STACK_TOP EQU TRANSITION_STACK_BASE + (TRANSITION_STACK_SIZE - 0x10)
PERCORE_VBASE_X64 EQU 0xFFFFFFFFB0000000
Handint_SYSCALL_Entry:
	SWAPGS

	MOV [GS:136], RSP ; Save user RSP to PERCORE.scratch
	MOV RSP, [GS:128] ; Load jump board stack from PERCORE.kernel_rsp

	; Phase A: Switch CR3 and jump to real kernel stack
	PUSH R12 ; Save R12 on transition stack
	MOV R12, CR3
	MOV [GS:144], R12 ; Save user CR3 to PERCORE.user_cr3

	; Switch to unified kernel page table if needed.
	; R12 = current/user CR3.
	PUSH R11 ; Save original RFLAGS
	MOV R11, ROOT_PAGING
	MOV R11, [R11] ; R11 = kernel CR3
	CMP R12, R11
	JE SYSCALL_SKIP_KERNEL_CR3
	MOV CR3, R11
SYSCALL_SKIP_KERNEL_CR3:
	POP R11 ; Restore RFLAGS
	
	; Switch RSP to the real kernel stack
	MOV RSP, [GS:392] ; PERCORE.kernel_stack
	
	; [FIX] Save user CR3 on the real kernel stack to survive context switches
	PUSH QWORD [GS:144]
	PUSH QWORD 0 ; Ring1 return flag, filled by Handint_SYSCALL
	
	; Restore R12
	MOV R12, [GS:128]
	MOV R12, [R12 - 8]

	; Build a syscall frame on the current thread's real kernel stack
	PUSH QWORD [GS:136] ; push user RSP as sp0
	PUSH RAX
	PUSH R15
	PUSH R14
	PUSH R13
	PUSH R12
	PUSH R11 ; original RFLAGS
	PUSH R10
	PUSH R9
	PUSH R8
	PUSH RDI
	PUSH RSI
	PUSH RBP
	PUSH RBX
	PUSH RDX
	PUSH RCX ; original RIP

	MOV RBP, RSP
	AND RSP, 0xFFFFFFFFFFFFFFF0

	; Save volatile registers
	PUSH RBP
	PUSH RDI
	PUSH RSI
	PUSH RDX
	PUSH R10
	PUSH R8
	PUSH R9
	PUSH RAX

	; Dispatch to C handler
	MOV  RDI, RBP
	MOV  RCX, R10
	CALL Handint_SYSCALL
	MOV  R10, RAX ; Save return value into R10 (safe across SYSRET)

	MOV  RSP, RBP

	; Restore context
	POP  RCX ; user RIP
	POP  RDX
	POP  RBX
	POP  RBP
	POP  RSI
	POP  RDI
	POP  R8
	POP  R9
	ADD  RSP, 8 ; Skip R10 slot, we already saved it
	POP  R11 ; user RFLAGS
	POP  R12
	POP  R13
	POP  R14
	POP  R15
	ADD  RSP, 8 ; Skip RAX slot
	
	; Now stack has: user RSP
	POP R8 ; R8 = user RSP
	
	POP RAX ; RAX = saved Ring1 return flag

	; [FIX] Pop user CR3 from the real kernel stack
	POP R9 ; R9 = user CR3
	
	; Keep interrupts masked through the CR3 and stack switch.
	CLI
	TEST RAX, RAX
	JNZ SYSCALL_RETURN_RING1

	; Switch to transition stack for return
	MOV RSP, [GS:128]
	
	; Restore user CR3 if needed.
	; R9 = user CR3.
	MOV RAX, CR3
	CMP RAX, R9
	JE SYSCALL_SKIP_USER_CR3
	MOV CR3, R9
SYSCALL_SKIP_USER_CR3:
	; Restore RAX (return value)
	MOV RAX, R10
	
	; Restore user RSP
	MOV RSP, R8
	
	; Return to the user-side GS state before SYSRET.
	SWAPGS
O64 SYSRET

SYSCALL_RETURN_RING1:
	; Build the privilege-changing IRETQ frame on the shared transition stack.
	MOV RSP, [GS:128]
	MOV RAX, [REL x64_syscall_ring1_ss]
	PUSH RAX
	PUSH R8
	PUSH R11
	MOV RAX, [REL x64_syscall_ring1_cs]
	PUSH RAX
	PUSH RCX

	; The frame remains mapped while restoring the caller's page table.
	MOV RAX, CR3
	CMP RAX, R9
	JE SYSCALL_RING1_CR3_READY
	MOV CR3, R9
SYSCALL_RING1_CR3_READY:
	MOV RAX, R10
	SWAPGS
	IRETQ


EXTERN interrupt_dispatcher
EXTERN x64_double_fault_emergency
EXTERN x64_transition_recovery_stack

GLOBAL Handint_Double_Fault_Emergency_Entry
Handint_Double_Fault_Emergency_Entry:
	CLI
	CLD
	MOV RDI, RSP ; IST1 frame: error code, RIP, CS, RFLAGS, RSP, SS
	; This entry may have arrived with a user CR3. Use the kernel page table
	; before touching the GOP framebuffer or any C++ globals.
	MOV RAX, ROOT_PAGING
	MOV RAX, [RAX]
	MOV CR3, RAX
	AND RSP, -16
	CALL x64_double_fault_emergency
.halt:
	HLT
	JMP .halt

GLOBAL Handint_Common_Stub_64
Handint_Common_Stub_64:
	TEST QWORD [RSP + 24], 3 ; From Ring 3?
	JZ IRQ64_FROM_RING0
	
	; From Ring 3
	SWAPGS
	
	; Save RAX so we can use it as a pointer to the transition stack
	MOV [GS:136], RAX 
	
	; Save current/user CR3
	MOV RAX, CR3
	MOV [GS:144], RAX
	; Switch CR3 to unified kernel CR3 if needed.
	MOV RAX, ROOT_PAGING
	MOV RAX, [RAX] ; RAX = kernel CR3
	CMP [GS:144], RAX
	JE IRQ64_SKIP_KERNEL_CR3

	MOV CR3, RAX

IRQ64_SKIP_KERNEL_CR3:
	
	; RSP points to the 7 words pushed by CPU/stub on the transition stack.
	MOV RAX, RSP 
	
	; Switch RSP to the real kernel stack
	MOV RSP, [GS:392]
	; Keep this interrupt's user CR3 on the thread stack across scheduling.
	PUSH QWORD [GS:144]
	
	; Copy the 7 words from transition stack to real stack
	PUSH QWORD [RAX + 48] ; SS
	PUSH QWORD [RAX + 40] ; RSP
	PUSH QWORD [RAX + 32] ; RFLAGS
	PUSH QWORD [RAX + 24] ; CS
	PUSH QWORD [RAX + 16] ; RIP
	PUSH QWORD [RAX + 8]  ; ErrorCode
	PUSH QWORD [RAX + 0]  ; IntNo
	
	; Restore RAX
	MOV RAX, [GS:136]
	JMP IRQ64_DO_PUSHA

IRQ64_FROM_RING0:
	PUSHA64
	; A same-ring exception can arrive while CR3 still belongs to a user task.
	MOV RAX, RSP
	MOV RDX, TRANSITION_STACK_BASE
	CMP RAX, RDX
	JB IRQ64_CALL_DISPATCHER
	MOV RDX, TRANSITION_STACK_TOP
	CMP RAX, RDX
	JAE IRQ64_CALL_DISPATCHER
	CLI

	; Move the complete saved frame to a separate recovery stack.
	; The transition stack and root CR3 address exist in both page tables.
	MOV RDX, CR3
	MOV RBX, ROOT_PAGING
	MOV RBX, [RBX]
	CMP RDX, RBX
	JE IRQ64_TRANSITION_ROOT_READY
	MOV CR3, RBX
IRQ64_TRANSITION_ROOT_READY:
	LEA RBX, [REL x64_transition_recovery_stack]
	ADD RBX, 0x4000
	SUB RBX, 0x10
	MOV [RBX - 8], RDX  ; Interrupted CR3
	MOV [RBX - 16], RAX ; Original frame pointer
	MOV QWORD [RBX - 24], 0 ; Whether GS needs restoring
	LEA RDI, [RBX - 24 - 176]
	MOV RSI, RAX
	MOV RCX, 22
	CLD
	REP MOVSQ
	LEA RSP, [RBX - 24 - 176]

	; SWAPGS may already have run in the interrupted return sequence.
	MOV ECX, 0xC0000101
	RDMSR
	SHL RDX, 32
	OR RAX, RDX
	MOV RDX, PERCORE_VBASE_X64
	CMP RAX, RDX
	JE IRQ64_TRANSITION_GS_READY
	SWAPGS
	MOV QWORD [RSP + 176], 1
IRQ64_TRANSITION_GS_READY:
	MOV RDI, RSP
	MOV RAX, RSP
	AND RSP, -16
	SUB RSP, 8
	PUSH RAX
	CALL interrupt_dispatcher
	POP RSP
	CLI

	; Copy C's modified frame back before restoring the interrupted CR3.
	MOV R8, [RSP + 184]
	MOV R9, [RSP + 192]
	MOV R10, [RSP + 176]
	MOV RSI, RSP
	MOV RDI, R8
	MOV RCX, 22
	CLD
	REP MOVSQ
	MOV RSP, R8
	TEST R10, R10
	JZ IRQ64_TRANSITION_GS_RESTORED
	SWAPGS
IRQ64_TRANSITION_GS_RESTORED:
	MOV RAX, CR3
	CMP RAX, R9
	JE IRQ64_TRANSITION_CR3_RESTORED
	MOV CR3, R9
IRQ64_TRANSITION_CR3_RESTORED:
	POPA64
	ADD RSP, 16
	IRETQ

IRQ64_DO_PUSHA:
	PUSHA64
IRQ64_CALL_DISPATCHER:
	MOV RDI, RSP ; Pass HardwareInterruptFrame*
	
	; Align stack to 16 bytes (System V ABI)
	MOV RAX, RSP
	AND RSP, -16
	SUB RSP, 8
	PUSH RAX
	
	CALL interrupt_dispatcher
	
	POP RSP
	POPA64
	
	TEST QWORD [RSP + 24], 3 ; Returning to Ring 3?
	JZ IRQ64_EXIT_RING0
	
	; Returning to Ring 3
	CLI
	MOV [GS:136], RAX ; Save RAX
	
	; Calculate transition stack address for the 7 words
	MOV RAX, [GS:128]
	SUB RAX, 56
	
	; Copy 7 words from real stack to transition stack
	PUSH R11
	MOV R11, [RSP + 8]  ; IntNo
	MOV [RAX + 0], R11
	MOV R11, [RSP + 16] ; ErrorCode
	MOV [RAX + 8], R11
	MOV R11, [RSP + 24] ; RIP
	MOV [RAX + 16], R11
	MOV R11, [RSP + 32] ; CS
	MOV [RAX + 24], R11
	MOV R11, [RSP + 40] ; RFLAGS
	MOV [RAX + 32], R11
	MOV R11, [RSP + 48] ; RSP
	MOV [RAX + 40], R11
	MOV R11, [RSP + 56] ; SS
	MOV [RAX + 48], R11
	; The saved CR3 sits above the 7-word frame (and the saved R11).
	; Reuse the IntNo slot, which is discarded before IRETQ.
	MOV R11, [RSP + 64]
	MOV [RAX + 0], R11
	POP R11
	
	; Switch RSP to transition stack
	MOV RSP, RAX
	
	; Restore user CR3 if needed.
	MOV RAX, CR3
	CMP RAX, [RSP + 0]; [GS:144]
	JE IRQ64_SKIP_USER_CR3

	MOV RAX, [RSP + 0]; [GS:144]
	MOV CR3, RAX

IRQ64_SKIP_USER_CR3:
	; Restore RAX
	MOV RAX, [GS:136]
	SWAPGS

IRQ64_EXIT_RING0:
	ADD RSP, 16 ; Skip IntNo and ErrorCode
	IRETQ

%macro IRQ_TRAMPOLINE_64 2
GLOBAL %1
%1:
	PUSH QWORD 0        ; Dummy Error Code
	PUSH QWORD %2       ; Interrupt ID
	JMP Handint_Common_Stub_64
%endmacro

; XHCI Interrupt
IRQ_TRAMPOLINE_64 Handint_XHCI_Entry, 0x40
IRQ_TRAMPOLINE_64 Handint_XHCI1_Entry, 0x42
IRQ_TRAMPOLINE_64 Handint_XHCI2_Entry, 0x43
IRQ_TRAMPOLINE_64 Handint_XHCI3_Entry, 0x44

; LAPIC Timer Interrupt
IRQ_TRAMPOLINE_64 Handint_LAPICT_Entry, 0x41

; COM2/4 Interrupt
IRQ_TRAMPOLINE_64 Handint_COM2_Entry, 0x23

; COM1/3 Interrupt
IRQ_TRAMPOLINE_64 Handint_COM1_Entry, 0x24

; PS/2 Keyboard Interrupt
IRQ_TRAMPOLINE_64 Handint_KBD_Entry, 0x21

; PS/2 Mouse Interrupt
IRQ_TRAMPOLINE_64 Handint_MOU_Entry, 0x74

; AHCI Interrupt
IRQ_TRAMPOLINE_64 Handint_AHCI_Entry, 0x72

; NVMe Interrupt
IRQ_TRAMPOLINE_64 Handint_NVME_Entry, 0x73

; ACPI Global System Interrupt broker
IRQ_TRAMPOLINE_64 Handint_ACPI_GSI_Entry, 0xA0

; Ring1 device interrupt vector pool
IRQ_TRAMPOLINE_64 Handint_PWDEV0_Entry, 0x78
IRQ_TRAMPOLINE_64 Handint_PWDEV1_Entry, 0x79
IRQ_TRAMPOLINE_64 Handint_PWDEV2_Entry, 0x7A
IRQ_TRAMPOLINE_64 Handint_PWDEV3_Entry, 0x7B
IRQ_TRAMPOLINE_64 Handint_PWDEV4_Entry, 0x7C
IRQ_TRAMPOLINE_64 Handint_PWDEV5_Entry, 0x7D
IRQ_TRAMPOLINE_64 Handint_PWDEV6_Entry, 0x7E
IRQ_TRAMPOLINE_64 Handint_PWDEV7_Entry, 0x7F
IRQ_TRAMPOLINE_64 Handint_PWDEV8_Entry, 0x82
IRQ_TRAMPOLINE_64 Handint_PWDEV9_Entry, 0x83
IRQ_TRAMPOLINE_64 Handint_PWDEV10_Entry, 0x84
IRQ_TRAMPOLINE_64 Handint_PWDEV11_Entry, 0x85
IRQ_TRAMPOLINE_64 Handint_PWDEV12_Entry, 0x86
IRQ_TRAMPOLINE_64 Handint_PWDEV13_Entry, 0x87
IRQ_TRAMPOLINE_64 Handint_PWDEV14_Entry, 0x88
IRQ_TRAMPOLINE_64 Handint_PWDEV15_Entry, 0x89
IRQ_TRAMPOLINE_64 Handint_PWDEV16_Entry, 0x8A
IRQ_TRAMPOLINE_64 Handint_PWDEV17_Entry, 0x8B
IRQ_TRAMPOLINE_64 Handint_PWDEV18_Entry, 0x8C
IRQ_TRAMPOLINE_64 Handint_PWDEV19_Entry, 0x8D
IRQ_TRAMPOLINE_64 Handint_PWDEV20_Entry, 0x8E
IRQ_TRAMPOLINE_64 Handint_PWDEV21_Entry, 0x8F
IRQ_TRAMPOLINE_64 Handint_PWDEV22_Entry, 0x90
IRQ_TRAMPOLINE_64 Handint_PWDEV23_Entry, 0x91
IRQ_TRAMPOLINE_64 Handint_PWDEV24_Entry, 0x92
IRQ_TRAMPOLINE_64 Handint_PWDEV25_Entry, 0x93
IRQ_TRAMPOLINE_64 Handint_PWDEV26_Entry, 0x94
IRQ_TRAMPOLINE_64 Handint_PWDEV27_Entry, 0x95
IRQ_TRAMPOLINE_64 Handint_PWDEV28_Entry, 0x96
IRQ_TRAMPOLINE_64 Handint_PWDEV29_Entry, 0x97
IRQ_TRAMPOLINE_64 Handint_PWDEV30_Entry, 0x98
IRQ_TRAMPOLINE_64 Handint_PWDEV31_Entry, 0x99

; Kernel PCI message vectors 0xD0..0xDF.
%assign vector 0xD0
%rep 16
	IRQ_TRAMPOLINE_64 Handint_DeviceMessage_%+vector, vector
	%assign vector vector + 1
%endrep

ALIGN 8
GLOBAL DeviceMessageInterruptEntries
DeviceMessageInterruptEntries:
%assign vector 0xD0
%rep 16
	DQ Handint_DeviceMessage_%+vector
	%assign vector vector + 1
%endrep
