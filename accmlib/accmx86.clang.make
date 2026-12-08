AASM = aasm # a/n/yasm
override arch=x86

# LLVM compiler and target setup
CC = clang -target i686-unknown-none-elf
CX = clang++ -target i686-unknown-none-elf
AR = llvm-ar
LD = ld.lld -m elf_i386

attr = -D_DEBUG -D_ACCM=0x8632 -I$(uincpath) -I$(uincpath)/c/ISO_IEC_STD -I$(uincpath)/c/API-POSIX -Iaccmlib/sysroot/usr/include

asmpref=_ae_
CRT0_SRC=accmlib/arch/x86/crt0.asm
CRT0_OBJ=$(dest_obj)/crt0.o
SYSROOT_TRIPLE=i686-mcca
SYSROOT_USR_LIB=accmlib/sysroot/usr/lib/$(SYSROOT_TRIPLE)
SYSROOT_CRT0=$(SYSROOT_USR_LIB)/crt0.o
SYSROOT_LIBC=$(SYSROOT_USR_LIB)/libc.a
SYSROOT_LIBC_PIC=$(SYSROOT_USR_LIB)/libc-pic.a
SYSROOT_LIBC_SO=$(SYSROOT_USR_LIB)/libc.so
asmfile=$(filter-out $(CRT0_SRC),$(wildcard $(ulibpath)/asm/x86/*.asm) $(wildcard $(ulibpath)/asm/x86/**/*.asm) $(wildcard accmlib/arch/x86/*.asm))

cplpref=_cc_
cplfile=$(wildcard $(ulibpath)/c/*.c) $(wildcard $(ulibpath)/c/**/*.c) $(wildcard $(ulibpath)/c/**/**/*.c) $(wildcard accmlib/*.c)

cpppref=_cx_
cppfile=$(wildcard $(ulibpath)/cpp/*.cpp) \
	$(wildcard $(ulibpath)/cpp/**/*.cpp) \
	$(wildcard $(ulibpath)/cpp/**/**/*.cpp) \
	$(wildcard $(ulibpath)/cpp/**/**/**/*.cpp) \
	$(wildcard accmlib/*.cpp) prehost/_auxiliary.cpp
cppfile += $(ulibpath)/cpp/System/Network/Layer/Application/HTTP.cpp

accm_lango_end_cpp := \
	$(wildcard $(ulibpath)/cpp/MCU/*.cpp) \
	$(wildcard $(ulibpath)/cpp/Lango/*end/*.cpp) \
	$(wildcard $(ulibpath)/cpp/Lango/*end/**/*.cpp) \
	$(wildcard $(ulibpath)/cpp/Lango/*end/**/**/*.cpp)
cppfile := $(filter-out $(accm_lango_end_cpp),$(cppfile))

dest_obj=$(uobjpath)/accm-$(arch)
COMWAN = -Wno-incompatible-library-redeclaration -Wno-invalid-constexpr -Wno-empty-body -Wno-unknown-warning-option
COMFLG = -m32 -fno-builtin -nostdlib -fno-stack-protector -O2 -fno-strict-aliasing $(COMWAN)

COMFLG_STA = $(COMFLG) -static
CFLAGS_STA=$(COMFLG_STA) $(attr)
XFLAGS_STA=$(CFLAGS_STA) -std=c++2a -fno-exceptions -fno-unwind-tables -fno-rtti -Wno-volatile -nostdinc++

COMFLG_PIC = $(COMFLG) -fPIC
CFLAGS_PIC=$(COMFLG_PIC) $(attr)
XFLAGS_PIC=$(CFLAGS_PIC) -std=c++2a -fno-exceptions -fno-unwind-tables -fno-rtti -Wno-volatile -nostdinc++

define asm_to_o
$(dest_obj)/$(asmpref)$(notdir $(1:.asm=.o)): $(1)
$(dest_obj)/$(asmpref)$(notdir $(1:.asm=.pic.o)): $(1)
endef
define gas_to_o
$(dest_obj)/$(gaspref)$(notdir $(1:.S=.o)): $(1)
$(dest_obj)/$(gaspref)$(notdir $(1:.S=.pic.o)): $(1)
endef
define c_to_o
$(dest_obj)/$(cplpref)$(notdir $(1:.c=.o)): $(1)
$(dest_obj)/$(cplpref)$(notdir $(1:.c=.pic.o)): $(1)
endef
define cpp_to_o
$(dest_obj)/$(cpppref)$(notdir $(1:.cpp=.o)): $(1)
$(dest_obj)/$(cpppref)$(notdir $(1:.cpp=.pic.o)): $(1)
endef

asmobjs=$(addprefix $(dest_obj)/$(asmpref),$(patsubst %asm,%o,$(notdir $(asmfile))))
gasobjs=$(addprefix $(dest_obj)/$(gaspref),$(patsubst %S,%o,$(notdir $(gasfile))))
cppobjs=$(addprefix $(dest_obj)/$(cpppref),$(patsubst %cpp,%o,$(notdir $(cppfile))))
cplobjs=$(addprefix $(dest_obj)/$(cplpref),$(patsubst %c,%o,$(notdir $(cplfile))))

asmobjs_pic=$(asmobjs:.o=.pic.o)
gasobjs_pic=$(gasobjs:.o=.pic.o)
cppobjs_pic=$(cppobjs:.o=.pic.o)
cplobjs_pic=$(cplobjs:.o=.pic.o)

.PHONY: all clean
all: $(SYSROOT_CRT0) $(SYSROOT_LIBC) $(SYSROOT_LIBC_PIC) $(SYSROOT_LIBC_SO)

$(dest_obj):
	mkdir -p $@

$(CRT0_OBJ) $(asmobjs) $(cplobjs) $(cppobjs) $(asmobjs_pic) $(cplobjs_pic) $(cppobjs_pic): | $(dest_obj)

$(SYSROOT_USR_LIB):
	mkdir -p $@

$(CRT0_OBJ): $(CRT0_SRC)
	@echo AS $(notdir $<)
	@aasm -f elf -o $@ $< -MD $(patsubst %.o,%.d,$@)

$(SYSROOT_CRT0): $(CRT0_OBJ) | $(SYSROOT_USR_LIB)
	@echo "CP $(notdir $@)"
	@cp $(CRT0_OBJ) $@

${dest_obj}/lib$(arch).a: $(asmobjs) $(cplobjs) $(cppobjs)
	@-rm -f $@
	@echo "AR $(notdir $@)"
	@${AR} -rcs $@ $^

$(SYSROOT_LIBC): ${dest_obj}/lib$(arch).a | $(SYSROOT_USR_LIB)
	@echo "CP $(notdir $@)"
	@cp $< $@

${dest_obj}/lib$(arch)-pic.a: $(asmobjs_pic) $(cplobjs_pic) $(cppobjs_pic)
	@-rm -f $@
	@echo "AR $(notdir $@)"
	@${AR} -rcs $@ $^

$(SYSROOT_LIBC_PIC): ${dest_obj}/lib$(arch)-pic.a | $(SYSROOT_USR_LIB)
	@echo "CP $(notdir $@)"
	@cp $< $@

# lld on purpose: the mini loader in subapps/dynamic only understands the relocation profile lld emits.
${dest_obj}/lib$(arch).so: $(asmobjs_pic) $(cplobjs_pic) $(cppobjs_pic)
	@-rm -f $@
	@echo "LD $(notdir $@)"
	@${LD} -shared -o $@ $^

$(SYSROOT_LIBC_SO): ${dest_obj}/lib$(arch).so | $(SYSROOT_USR_LIB)
	@echo "CP $(notdir $@)"
	@cp $< $@


$(foreach src,$(asmfile),$(eval $(call asm_to_o,$(src))))
$(foreach src,$(gasfile),$(eval $(call gas_to_o,$(src))))
$(foreach src,$(cplfile),$(eval $(call c_to_o,$(src))))
$(foreach src,$(cppfile),$(eval $(call cpp_to_o,$(src))))

# do in linux, or output win-format


_ae_%.o:
	@echo AS $(notdir $<)
	@aasm -f elf        -o $@ $< -MD $(patsubst %.o,%.d,$@)

_cc_%.o:
	@echo CC $(notdir $<)
	@${CC} ${CFLAGS_STA} -c -o $@ $< -MMD -MF $(patsubst %.o,%.d,$@) -MT $@

_cx_%.o:
	@echo CX $(notdir $<)
	@${CX} ${XFLAGS_STA} -c -o $@ $< -MMD -MF $(patsubst %.o,%.d,$@) -MT $@

_ae_%.pic.o:
	@echo AS $(notdir $<) DYN
	@aasm -f elf -D_DYNLINK_ -o $@ $< -MD $(patsubst %.o,%.d,$@)

_cc_%.pic.o:
	@echo CC $(notdir $<) DYN
	@${CC} ${CFLAGS_PIC} -c -o $@ $< -MMD -MF $(patsubst %.o,%.d,$@) -MT $@

_cx_%.pic.o:
	@echo CX $(notdir $<) DYN
	@${CX} ${XFLAGS_PIC} -c -o $@ $< -MMD -MF $(patsubst %.o,%.d,$@) -MT $@

-include $(dest_obj)/*.d
