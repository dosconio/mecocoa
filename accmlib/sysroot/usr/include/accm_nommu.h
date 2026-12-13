// ASCII C/C++ TAB4 LF
// ModuTitle: Accm NoMMU executable heap reservation
#ifndef ACCM_NOMMU_H_
#define ACCM_NOMMU_H_

#include <c/stdinc.h>

#define ACCM_NOMMU_NOTE_OWNER "MCCA"
#define ACCM_NOMMU_HEAP_NOTE_TYPE 1
#define ACCM_NOMMU_HEAP_NOTE_VERSION 1
#define ACCM_NOMMU_HEAP_NOTE_WORDS 2
#define ACCM_NOMMU_NOTE_ALIGNMENT 4
#define ACCM_NOMMU_STRINGIFY_IMPL(value) #value
#define ACCM_NOMMU_STRINGIFY(value) ACCM_NOMMU_STRINGIFY_IMPL(value)

#if defined(_ACCM) && defined(__arm__) && (defined(__GNUC__) || defined(__clang__))
// ELF gABI Note Section / GNU as ARM %note: invoke once per executable at file scope, never in a shared header.
#define MCCA_NOMMU_HEAP_RESERVE(bytes) \
	_ASM( \
		".if (" ACCM_NOMMU_STRINGIFY(bytes) ") < 0\n" \
		".error \"negative NoMMU heap reservation\"\n" \
		".endif\n" \
		".if (" ACCM_NOMMU_STRINGIFY(bytes) ") > 0xffffffff\n" \
		".error \"NoMMU heap reservation exceeds 32 bits\"\n" \
		".endif\n" \
		".pushsection .note.mcca.heap,\"a\",%note\n" \
		".balign " ACCM_NOMMU_STRINGIFY(ACCM_NOMMU_NOTE_ALIGNMENT) "\n" \
		".global __mcca_heap_note\n" \
		".hidden __mcca_heap_note\n" \
		"__mcca_heap_note:\n" \
		".long 2f-1f, 4f-3f, " ACCM_NOMMU_STRINGIFY(ACCM_NOMMU_HEAP_NOTE_TYPE) "\n" \
		"1: .asciz \"" ACCM_NOMMU_NOTE_OWNER "\"\n" \
		"2: .balign " ACCM_NOMMU_STRINGIFY(ACCM_NOMMU_NOTE_ALIGNMENT) "\n" \
		"3: .long " ACCM_NOMMU_STRINGIFY(ACCM_NOMMU_HEAP_NOTE_VERSION) "\n" \
		".long " ACCM_NOMMU_STRINGIFY(bytes) "\n" \
		"4: .popsection\n" \
	);
#else
// Other targets keep their existing heap policy and emit no ARM ELF note.
#define MCCA_NOMMU_HEAP_RESERVE(bytes)
#endif

#endif
