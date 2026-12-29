// ASCII ASM TAB4 LF
// ModuTitle: User library - ARM32 syscall entry and process startup

	.syntax unified
	.thumb
	.text

	.global syscall_bridge
	.thumb_func
syscall_bridge:
	svc #0
	bx lr

#if defined(__ARM_ARCH_7A__)
	.global __sigrestorer
	.thumb_func
__sigrestorer:
	movs r0, #0x16// syscall_t::SIGR; the kernel must restore the saved signal frame.
	svc #0
	udf #0// A successful sigreturn never returns here.
#endif

	.global _start
	.thumb_func
_start:
	push {r0, r1, r2, r3}
	bl _init_environ
	bl _preprocess
	pop {r0, r1, r2, r3}
	bl main
	mov r1, r0
	movs r0, #2// syscall_t::EXIT
	movs r2, #0
	movs r3, #0
	bl syscall_bridge
	b .
