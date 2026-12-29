// ASCII GAS TAB4 LF

	.syntax unified
	.cpu cortex-a7
	.fpu neon-vfpv4
	.eabi_attribute 24, 1
	.eabi_attribute 25, 1

	.equ MODE_SVC, 0x13
	.equ MODE_SYS, 0x1F
	.equ CPSR_T, 0x20
	.equ CPSR_I, 0x80
	.equ FPEXC_EN, 0x40000000

// NormalTaskContext offsets: unisym/inc/c/task.h, AArch32 layout.
	.equ CTX_SP, 0x34
	.equ CTX_LR, 0x38
	.equ CTX_PC, 0x3C
	.equ CTX_CPSR, 0x40
	.equ CTX_SPSR, 0x44
	.equ CTX_SP_SVC, 0x4C
	.equ CTX_LR_SVC, 0x50
	.equ CTX_TTBR0, 0x8C
	.equ CTX_TTBR1, 0x90
	.equ CTX_TTBCR, 0x94
	.equ CTX_DACR, 0x98
	.equ CTX_CONTEXTIDR, 0x9C
	.equ CTX_VFP, 0xA0
	.equ CTX_FPSCR, 0x1A0
	.equ CTX_FPEXC, 0x1A4

	.extern IRQ_GetActiveIRQ
	.extern interrupt_dispatcher
	.extern IRQ_EndOfInterrupt
	.extern _ZN7Taskman8ScheduleEb // Taskman::Schedule(bool)
	.extern exception_handler
	.extern ResolveUserDataAbort
	.extern DataAbortFatal
	.extern syscall

// Return the registration bounds collected by the kernel linker script.
	.section .text.RMOD_BoundBase, "ax", %progbits
	.balign 4
	.thumb
	.global RMOD_BoundBase
	.type RMOD_BoundBase, %function
	.thumb_func
RMOD_BoundBase:
	ldr	r0, =__init_rmod_ento
	bx	lr
	.size RMOD_BoundBase, .-RMOD_BoundBase
	.ltorg

	.section .text.RMOD_BoundLimit, "ax", %progbits
	.balign 4
	.thumb
	.global RMOD_BoundLimit
	.type RMOD_BoundLimit, %function
	.thumb_func
RMOD_BoundLimit:
	ldr	r0, =__init_rmod_endo
	bx	lr
	.size RMOD_BoundLimit, .-RMOD_BoundLimit
	.ltorg

// ARM ARM DDI 0406C: preserve the exception LR and SPSR before calling C++.
// ExceptionFrame in handler.cpp mirrors this 120-byte integer-only snapshot.
	.equ EXC_FRAME_SIZE, 120
	.macro fatal_exception name, number
	.section .text.\name, "ax", %progbits
	.balign 4
	.thumb
	.global \name
	.type \name, %function
	.thumb_func
\name:
	cpsid	if
	sub	sp, sp, #EXC_FRAME_SIZE
	stmia	sp, {r0-r12}
	str	lr, [sp, #52]
	mov	r0, #\number
	b.w	.Lexception_capture
	.size \name, .-\name
	.endm

	fatal_exception Undef_Handler, 1
	fatal_exception PAbt_Handler, 3
	.section .text.DAbt_Handler, "ax", %progbits
	.balign 4
	.thumb
	.global DAbt_Handler
	.type DAbt_Handler, %function
	.thumb_func
DAbt_Handler:
	cpsid	if
	// DataAbort LR points eight bytes past the faulting instruction.
	sub	lr, lr, #8
	// Save the abort return frame on the current task's SVC stack.
	srsdb	sp!, #MODE_SVC
	cps	#MODE_SVC
	stmdb	sp!, {r0-r12, lr}
	mov	r4, sp

	// Only user-mode aborts may be resumed; kernel aborts remain fatal.
	ldr	r0, [r4, #60]
	and	r1, r0, #0x1f
	cmp	r1, #0x10
	bne	.Ldabt_unhandled

	// Pass DFAR and DFSR to the existing VMA fault resolver.
	mrc	p15, 0, r0, c6, c0, 0
	mov	r5, r0
	mrc	p15, 0, r1, c5, c0, 0
	mov	r6, r1
	bl	ResolveUserDataAbort
	cmp	r0, #0
	bne	.Ldabt_retry

	// Preserve the old diagnostic path for an unhandled user abort.
	mov	r0, r4
	mov	r1, r5
	mov	r2, r6
	ldr	r3, [r4, #56]
	bl	DataAbortFatal
	b	.Ldabt_stop

.Ldabt_retry:
	mov	sp, r4
	ldmia	sp!, {r0-r12, lr}
	// Restore SPSR and retry the instruction that faulted.
	rfeia	sp!
	.size DAbt_Handler, .-DAbt_Handler
	.ltorg

.Ldabt_unhandled:
	mrc	p15, 0, r5, c6, c0, 0
	mrc	p15, 0, r6, c5, c0, 0
	mov	r0, r4
	mov	r1, r5
	mov	r2, r6
	ldr	r3, [r4, #56]
	bl	DataAbortFatal
.Ldabt_stop:
	cpsid	if
	wfi
	b	.Ldabt_stop
	fatal_exception Rsvd_Handler, 5
	fatal_exception FIQ_Handler, 7

	.section .text.exception_capture, "ax", %progbits
	.balign 4
	.thumb
	.thumb_func
.Lexception_capture:
	mov	r6, sp
	str	r0, [r6, #104]
	mrs	r1, spsr
	str	r1, [r6, #56]
	add	r2, sp, #EXC_FRAME_SIZE
	str	r2, [r6, #60]
	mrs	r7, cpsr
	str	r7, [r6, #72]
	ldr	r2, =.Lexception_active
	ldr	r3, [r2]
	cmp	r3, #0
	bne	.Lexception_halt
	mov	r3, #1
	str	r3, [r2]

	mrc	p15, 0, r2, c5, c0, 0
	str	r2, [r6, #76]
	mrc	p15, 0, r2, c5, c0, 1
	str	r2, [r6, #80]
	mrc	p15, 0, r2, c6, c0, 0
	str	r2, [r6, #84]
	mrc	p15, 0, r2, c6, c0, 2
	str	r2, [r6, #88]
	mrc	p15, 0, r2, c1, c0, 0
	str	r2, [r6, #92]
	mrc	p15, 0, r2, c2, c0, 0
	str	r2, [r6, #96]
	mrc	p15, 0, r2, c3, c0, 0
	str	r2, [r6, #100]
	mrc	p15, 0, r2, c12, c0, 0
	str	r2, [r6, #108]
	mrc	p15, 0, r2, c2, c0, 2
	str	r2, [r6, #116]

// User and System share SP/LR. Never enter unprivileged mode while capturing banks.
	mov	r2, #0
	str	r2, [r6, #64]
	str	r2, [r6, #68]
	str	r2, [r6, #112]
	and	r1, r1, #31
	cmp	r1, #0x10
	it	eq
	moveq	r1, #MODE_SYS
	cmp	r1, #MODE_SYS
	beq	.Lexception_source_valid
	cmp	r1, #MODE_SVC
	beq	.Lexception_source_valid
	cmp	r1, #0x12
	beq	.Lexception_source_valid
	cmp	r1, #0x17
	beq	.Lexception_source_valid
	cmp	r1, #0x1B
	beq	.Lexception_source_valid
	cmp	r1, #0x11
	bne	.Lexception_report
.Lexception_source_valid:
	and	r2, r7, #31
	cmp	r1, r2
	beq	.Lexception_same_mode
	bic	r2, r7, #31
	orr	r2, r2, r1
	msr	cpsr_c, r2
	isb
	mov	r3, sp
	mov	r4, lr
	add	r5, r6, #32
	stmia	r5, {r8-r12}
	msr	cpsr_c, r7
	isb
	str	r3, [r6, #64]
	str	r4, [r6, #68]
	mov	r2, #3
	str	r2, [r6, #112]
	b	.Lexception_report
.Lexception_same_mode:
// The hardware has overwritten this bank's LR; only the pre-entry SP is recoverable.
	ldr	r2, [r6, #60]
	str	r2, [r6, #64]
	mov	r2, #1
	str	r2, [r6, #112]
.Lexception_report:
	mov	r0, r6
	ldr	sp, =.Lexception_stack_top
	bl	exception_handler
.Lexception_halt:
	cpsid	if
	wfi
	b	.Lexception_halt
	.ltorg

	.section .bss.exception_stack, "aw", %nobits
	.balign 8
.Lexception_stack:
	.space 4096
.Lexception_stack_top:
.Lexception_active:
	.space 4

// ARM ARM DDI 0406C: SVC's LR already names the next instruction; do not subtract four.
// Save the return pair and VFP state on this task's SVC stack before allowing IRQs.
	.section .text.SVC_Handler, "ax", %progbits
	.balign 4
	.thumb
	.global SVC_Handler
	.type SVC_Handler, %function
	.thumb_func
SVC_Handler:
	cpsid	if
	srsdb	sp!, #MODE_SVC
	stmdb	sp!, {r0-r12, lr}
	mov	r4, sp
	mov	r0, sp
	bic	r0, r0, #7
	mov	sp, r0
	sub	sp, sp, #264

	vmrs	r0, fpexc
	str	r0, [sp, #260]
	orr	r1, r0, #FPEXC_EN
	vmsr	fpexc, r1
	isb
	vmrs	r0, fpscr
	str	r0, [sp, #256]
	mov	r0, sp
	vstmia	r0!, {d0-d15}
	vmrs	r1, mvfr0
	and	r1, r1, #15
	cmp	r1, #2
	bne	.Lsvc_fp_saved
	vstmia	r0, {d16-d31}
.Lsvc_fp_saved:
	clrex
// The saved CPSR follows 56 bytes of registers and the four-byte return PC.
	ldr	r0, [r4, #60]
	tst	r0, #CPSR_I
	bne	.Lsvc_dispatch
	cpsie	i
.Lsvc_dispatch:
	ldmia	r4, {r0-r3}
	bl	syscall
	cpsid	if
	str	r0, [r4]

	mov	r0, sp
	vldmia	r0!, {d0-d15}
	vmrs	r1, mvfr0
	and	r1, r1, #15
	cmp	r1, #2
	bne	.Lsvc_fp_restored
	vldmia	r0, {d16-d31}
.Lsvc_fp_restored:
	ldr	r0, [sp, #256]
	vmsr	fpscr, r0
	ldr	r0, [sp, #260]
	vmsr	fpexc, r0
	mov	sp, r4
	ldmia	sp!, {r0-r12, lr}
	clrex
	rfeia	sp!
	.size SVC_Handler, .-SVC_Handler

// Complete GIC acknowledgement, dispatch and EOI before invoking the scheduler.
// Exception-mode stacks other than SVC remain processor-owned, not task-owned.
	.section .text.IRQ_Entry, "ax", %progbits
	.balign 4
	.thumb
	.global IRQ_Entry
	.type IRQ_Entry, %function
	.thumb_func
IRQ_Entry:
	cpsid	if
	sub	lr, lr, #4
	srsdb	sp!, #MODE_SVC
	cps	#MODE_SVC
	stmdb	sp!, {r0-r12, lr}
	mov	r4, sp
	mov	r0, sp
	bic	r0, r0, #7
	mov	sp, r0
	sub	sp, sp, #264

	vmrs	r0, fpexc
	str	r0, [sp, #260]
	orr	r1, r0, #FPEXC_EN
	vmsr	fpexc, r1
	isb
	vmrs	r0, fpscr
	str	r0, [sp, #256]
	mov	r0, sp
	vstmia	r0!, {d0-d15}
	vmrs	r1, mvfr0
	and	r1, r1, #15
	cmp	r1, #2
	bne	.Lirq_fp_saved
	vstmia	r0, {d16-d31}
.Lirq_fp_saved:
	clrex
	bl	IRQ_GetActiveIRQ
	mov	r5, r0
	ubfx	r0, r5, #0, #10
	cmp	r0, #1020
	bhs	.Lirq_restore
	bl	interrupt_dispatcher
	mov	r6, r0
	cpsid	if
	dsb	sy
	mov	r0, r5
	bl	IRQ_EndOfInterrupt
	dsb	sy
	cmp	r6, #0
	beq	.Lirq_restore
	mov	r0, #0
	bl	_ZN7Taskman8ScheduleEb
.Lirq_restore:
	cpsid	if

	mov	r0, sp
	vldmia	r0!, {d0-d15}
	vmrs	r1, mvfr0
	and	r1, r1, #15
	cmp	r1, #2
	bne	.Lirq_fp_restored
	vldmia	r0, {d16-d31}
.Lirq_fp_restored:
	ldr	r0, [sp, #256]
	vmsr	fpscr, r0
	ldr	r0, [sp, #260]
	vmsr	fpexc, r0
	mov	sp, r4
	ldmia	sp!, {r0-r12, lr}
	clrex
	rfeia	sp!
	.size IRQ_Entry, .-IRQ_Entry

// Called from System or SVC mode: r0=next, r1=current, r2=old IRQ enable state.
// CPSR.F must already mask FIQ, or FIQ handlers must not access scheduler state.
	.section .text.SwitchTaskContext, "ax", %progbits
	.balign 4
	.arm
	.global SwitchTaskContext
	.type SwitchTaskContext, %function
SwitchTaskContext:
	stmia	r1, {r0-r12}
	mrs	r3, cpsr
	cpsid	if
	cmp	r2, #0
	orreq	r3, r3, #CPSR_I
	bicne	r3, r3, #CPSR_I
	bic	r3, r3, #CPSR_T
	tst	lr, #1
	orrne	r3, r3, #CPSR_T
	str	r3, [r1, #CTX_CPSR]
	bic	r3, lr, #1
	str	r3, [r1, #CTX_PC]

	cps	#MODE_SYS
	str	sp, [r1, #CTX_SP]
	str	lr, [r1, #CTX_LR]
	cps	#MODE_SVC
	str	sp, [r1, #CTX_SP_SVC]
	str	lr, [r1, #CTX_LR_SVC]
	mrs	r3, spsr
	str	r3, [r1, #CTX_SPSR]

	mrc	p15, 0, r3, c2, c0, 0
	str	r3, [r1, #CTX_TTBR0]
	mrc	p15, 0, r3, c2, c0, 1
	str	r3, [r1, #CTX_TTBR1]
	mrc	p15, 0, r3, c2, c0, 2
	str	r3, [r1, #CTX_TTBCR]
	mrc	p15, 0, r3, c3, c0, 0
	str	r3, [r1, #CTX_DACR]
	mrc	p15, 0, r3, c13, c0, 1
	str	r3, [r1, #CTX_CONTEXTIDR]

	vmrs	r3, fpexc
	str	r3, [r1, #CTX_FPEXC]
	tst	r3, #FPEXC_EN
	beq	.Lswitch_fp_saved
	vmrs	r3, fpscr
	str	r3, [r1, #CTX_FPSCR]
	add	r2, r1, #CTX_VFP
	vstmia	r2!, {d0-d15}
	vmrs	r3, mvfr0
	and	r3, r3, #15
	cmp	r3, #2
	vstmiaeq r2, {d16-d31}
.Lswitch_fp_saved:
	b	DirectTaskContext
	.size SwitchTaskContext, .-SwitchTaskContext

// Initial contexts must supply PC/CPSR, both stacks and all five MMU register values.
// Short-descriptor address spaces must share kernel code, contexts and SVC stacks.
// ARM ARM DDI 0406C: SRS/RFE exception return and CP15 VMSA register operations.
	.section .text.DirectTaskContext, "ax", %progbits
	.balign 4
	.global DirectTaskContext
	.type DirectTaskContext, %function
DirectTaskContext:
	cpsid	if
	cps	#MODE_SVC
	mov	r4, #0
	mrc	p15, 0, r2, c2, c0, 0
	ldr	r3, [r0, #CTX_TTBR0]
	cmp	r2, r3
	orrne	r4, r4, #1
	mrc	p15, 0, r2, c2, c0, 1
	ldr	r3, [r0, #CTX_TTBR1]
	cmp	r2, r3
	orrne	r4, r4, #1
	mrc	p15, 0, r2, c2, c0, 2
	ldr	r3, [r0, #CTX_TTBCR]
	cmp	r2, r3
	orrne	r4, r4, #1
	mrc	p15, 0, r2, c3, c0, 0
	ldr	r3, [r0, #CTX_DACR]
	cmp	r2, r3
	orrne	r4, r4, #1
	mrc	p15, 0, r2, c13, c0, 1
	ldr	r3, [r0, #CTX_CONTEXTIDR]
	cmp	r2, r3
	orrne	r4, r4, #1
	cmp	r4, #0
	beq	.Ldirect_mmu_restored
	dsb	sy
	mov	r2, #0
	mcr	p15, 0, r2, c13, c0, 1
	isb
	ldr	r2, [r0, #CTX_TTBCR]
	mcr	p15, 0, r2, c2, c0, 2
	isb
	ldr	r2, [r0, #CTX_TTBR1]
	mcr	p15, 0, r2, c2, c0, 1
	ldr	r2, [r0, #CTX_TTBR0]
	mcr	p15, 0, r2, c2, c0, 0
	ldr	r2, [r0, #CTX_DACR]
	mcr	p15, 0, r2, c3, c0, 0
	isb
	mov	r2, #0
	mcr	p15, 0, r2, c8, c7, 0
	dsb	sy
	isb
	ldr	r2, [r0, #CTX_CONTEXTIDR]
	mcr	p15, 0, r2, c13, c0, 1
	isb
.Ldirect_mmu_restored:
	ldr	r3, [r0, #CTX_FPEXC]
	vmsr	fpexc, r3
	isb
	tst	r3, #FPEXC_EN
	beq	.Ldirect_fp_restored
	add	r2, r0, #CTX_VFP
	vldmia	r2!, {d0-d15}
	vmrs	r3, mvfr0
	and	r3, r3, #15
	cmp	r3, #2
	vldmiaeq r2, {d16-d31}
	ldr	r3, [r0, #CTX_FPSCR]
	vmsr	fpscr, r3
.Ldirect_fp_restored:
	cps	#MODE_SYS
	ldr	sp, [r0, #CTX_SP]
	ldr	lr, [r0, #CTX_LR]
	cps	#MODE_SVC
	ldr	sp, [r0, #CTX_SP_SVC]
	ldr	lr, [r0, #CTX_LR_SVC]
	ldr	r2, [r0, #CTX_SPSR]
	msr	spsr_cxsf, r2
	ldr	r2, [r0, #CTX_PC]
	ldr	r3, [r0, #CTX_CPSR]
	stmdb	sp!, {r2, r3}
	clrex
	ldmia	r0, {r0-r12}
	rfeia	sp!
	.size DirectTaskContext, .-DirectTaskContext

	.section .note.GNU-stack, "", %progbits
