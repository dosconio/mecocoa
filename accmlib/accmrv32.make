AASM = aasm # a/n/yasm
arch=riscv32

asmpref=_ag_
asmfile=$(wildcard accmlib/arch/riscv/*.S)
asmobjs=$(patsubst %S, %o, $(asmfile))

cplpref=_cc_
cplfile=$(wildcard $(ulibpath)/c/*.c) $(wildcard $(ulibpath)/c/**/*.c) $(wildcard $(ulibpath)/c/**/**/*.c) $(wildcard accmlib/*.c)
cplobjs=$(patsubst %c, %o, $(cplfile))

cpppref=_cx_
cppfile=$(wildcard $(ulibpath)/cpp/*.cpp) $(wildcard $(ulibpath)/cpp/Datype/*.cpp) $(wildcard accmlib/*.cpp) $(ulibpath)/cpp/lango/lango-cpp.cpp
cppfile += $(ulibpath)/cpp/Auxiliary/TableToxxxer.cpp
cppfile += $(ulibpath)/cpp/System/Network/Layer/Application/HTTP.cpp
accm_lango_end_cpp := \
	$(wildcard $(ulibpath)/cpp/MCU/*.cpp) \
	$(wildcard $(ulibpath)/cpp/Lango/*end/*.cpp) \
	$(wildcard $(ulibpath)/cpp/Lango/*end/**/*.cpp) \
	$(wildcard $(ulibpath)/cpp/Lango/*end/**/**/*.cpp)
cppfile := $(filter-out $(accm_lango_end_cpp),$(cppfile))
cppobjs=$(patsubst %cpp, %o, $(cppfile))

dest_obj=$(uobjpath)/accm-$(arch)

RISCV_ELF_EXISTS := $(shell command -v riscv64-elf-gcc 2>/dev/null)
RISCV_UNKNOWN_EXISTS := $(shell command -v riscv64-unknown-elf-gcc 2>/dev/null)
ifeq ($(RISCV_ELF_EXISTS),)
    GPREF := riscv64-unknown-elf-
else
    GPREF := riscv64-elf-
endif

CFLAGS += -fno-builtin -Wall -Wno-unused-variable -Wno-unused-function -Wno-parentheses
CFLAGS += -march=rv32g -mabi=ilp32
CFLAGS += -I$(uincpath) -I$(uincpath)/c/ISO_IEC_STD -I$(uincpath)/c/API-POSIX -Iaccmlib/sysroot/usr/include -D_ACCM=0x1032 -D_OPT_RISCV32 -D_DEBUG
CFLAGS += -fno-strict-aliasing -fno-exceptions -fno-stack-protector
CFLAGS += -g
XFLAGS  = $(CFLAGS) -fno-rtti -fno-use-cxa-atexit
G_DBG   = gdb-multiarch
CC      = ${GPREF}gcc -O2
CX      = ${GPREF}g++ -O2

# do in linux, or output win-format

.PHONY: all delall
all: delall $(asmobjs) $(cplobjs) $(cppobjs)
	@echo AR lib$(arch).a
	@${AR} -rcs ${dest_obj}/lib$(arch).a ${dest_obj}/*.o

delall:
	mkdir $(uobjpath)/accm-$(arch) -p
	@-rm ${dest_obj}/lib$(arch).a
	@-rm -rf $(uobjpath)/accm-$(arch)/*

%.o: %.S
	@echo "AS $(<)"
	@${CC} -c ${CFLAGS} $(<) -o $(dest_obj)/$(asmpref)$(notdir $(@))

%.o: %.c
	@echo "CC $(<)"
	@$(CC) $(CFLAGS) -c $< -o $(dest_obj)/$(cplpref)$(notdir $@) ||\
		ret 1 "!! Panic When: $(CC) $(CFLAGS) -c $< -o $(dest_obj)/$(cplpref)$(notdir $@)"
%.o: %.cpp
	@echo "CX $(<)"
	@$(CX) $(XFLAGS) -c $< -o $(dest_obj)/$(cpppref)$(notdir $@) ||\
		ret 1 "!! Panic When: $(CX) $(XFLAGS) -c $< -o $(dest_obj)/$(cplpref)$(notdir $@)"

