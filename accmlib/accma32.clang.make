AASM = aasm # a/n/yasm
arch=a32
cpu ?= all
.DEFAULT_GOAL := all

ifeq ($(strip $(uobjpath)),)
$(error uobjpath is empty; set it before building or cleaning)
endif

ifeq ($(cpu),all)
# Separate make instances keep target flags and dependency files isolated.
.PHONY: all clean all-cm7 all-ca7 clean-cm7 clean-ca7
all: all-cm7 all-ca7
clean: clean-cm7 clean-ca7

all-cm7 all-ca7:
	+$(MAKE) -f accmlib/accma32.clang.make cpu=$(patsubst all-%,%,$@) all

clean-cm7 clean-ca7:
	+$(MAKE) -f accmlib/accma32.clang.make cpu=$(patsubst clean-%,%,$@) clean
else
ifeq ($(cpu),cm7)
TARGET_TRIPLE := armv7em-none-eabihf
CPUFLAGS := -mcpu=cortex-m7 -mthumb -mfloat-abi=hard -mfpu=fpv5-d16
SYSROOT_TRIPLE := armv7em-mcca-eabihf
CRT0_OBJECT := others-a.pic.o
else ifeq ($(cpu),ca7)
TARGET_TRIPLE := armv7a-none-eabihf
CPUFLAGS := -mcpu=cortex-a7 -mthumb -mfloat-abi=hard -mfpu=vfpv4-d16
SYSROOT_TRIPLE := armv7a-mcca-eabihf
CRT0_OBJECT := others-a.o
else
$(error Unsupported cpu '$(cpu)'; use all, cm7 or ca7)
endif

# ARM32 bare-metal targets for the Mecocoa M-profile and A-profile ports.
CC = clang --target=$(TARGET_TRIPLE)
CX = clang++ --target=$(TARGET_TRIPLE)
AR = llvm-ar
# the clang driver drops -shared for this bare-metal target, so link the .so directly
LD = ld.lld

asmpref=_ag_
asmfile=$(wildcard accmlib/arch/arm32/*.S)

cplpref=_cc_
cplfile=$(wildcard $(ulibpath)/c/*.c) $(wildcard $(ulibpath)/c/**/*.c) $(wildcard $(ulibpath)/c/**/**/*.c) $(wildcard accmlib/*.c)

cpppref=_cx_
cppfile=$(wildcard $(ulibpath)/cpp/*.cpp) \
	$(wildcard $(ulibpath)/cpp/**/*.cpp) \
	$(wildcard $(ulibpath)/cpp/**/**/*.cpp) \
	$(wildcard $(ulibpath)/cpp/**/**/**/*.cpp) \
	$(wildcard accmlib/*.cpp) prehost/_auxiliary.cpp
cppfile += $(ulibpath)/cpp/System/Network/Layer/Application/HTTP.cpp

# Exclude the Lango compiler frontends and backends from the user library.
accm_lango_end_cpp := \
	$(wildcard $(ulibpath)/cpp/MCU/*.cpp) \
	$(wildcard $(ulibpath)/cpp/Lango/*end/*.cpp) \
	$(wildcard $(ulibpath)/cpp/Lango/*end/**/*.cpp) \
	$(wildcard $(ulibpath)/cpp/Lango/*end/**/**/*.cpp)
cppfile := $(filter-out $(accm_lango_end_cpp),$(cppfile))

dest_obj=$(uobjpath)/accm-$(arch)-$(cpu)
# Each CPU publishes its hard-float libraries under its own sysroot triplet.
SYSROOT_USR_LIB=accmlib/sysroot/usr/lib/$(SYSROOT_TRIPLE)
SYSROOT_CRT0=$(SYSROOT_USR_LIB)/crt0.o
SYSROOT_LIBC=$(SYSROOT_USR_LIB)/libc.a
SYSROOT_LIBC_PIC=$(SYSROOT_USR_LIB)/libc-pic.a

COMWAN = -Wall -Wno-unused-variable -Wno-unused-function -Wno-parentheses -Wno-incompatible-library-redeclaration -Wno-invalid-constexpr -Wno-empty-body -Wno-unknown-warning-option
COMFLG = -O2 -fno-builtin -nostdlib -nostdinc++ -fno-stack-protector -fno-strict-aliasing $(COMWAN)
COMFLG += $(CPUFLAGS)
COMFLG += -ffunction-sections -fdata-sections
ifeq ($(cpu),ca7)
COMFLG += -fno-pic -fno-pie
endif
# the POSIX API layer names id_t/pid_t/uid_t as macros, so the C library must not typedef them
attr = -I$(uincpath) -I$(uincpath)/c/ISO_IEC_STD -I$(uincpath)/c/API-POSIX -Iaccmlib/sysroot/usr/include -D_ACCM=0x2032 -D_OPT_ARM32 -D_DEBUG
attr += -D_ID_T_DECLARED -D_PID_T_DECLARED -D_UID_T_DECLARED

CFLAGS_STA = $(COMFLG) $(attr)
XFLAGS_STA = $(CFLAGS_STA) -fno-exceptions -fno-rtti -fno-use-cxa-atexit

CFLAGS_PIC = $(COMFLG) -fPIC $(attr)
XFLAGS_PIC = $(CFLAGS_PIC) -fno-exceptions -fno-rtti -fno-use-cxa-atexit

define gas_to_o
$(dest_obj)/$(asmpref)$(notdir $(1:.S=.o)): $(1)
$(dest_obj)/$(asmpref)$(notdir $(1:.S=.pic.o)): $(1)
endef
define c_to_o
$(dest_obj)/$(cplpref)$(notdir $(1:.c=.o)): $(1)
$(dest_obj)/$(cplpref)$(notdir $(1:.c=.pic.o)): $(1)
endef
define cpp_to_o
$(dest_obj)/$(cpppref)$(notdir $(1:.cpp=.o)): $(1)
$(dest_obj)/$(cpppref)$(notdir $(1:.cpp=.pic.o)): $(1)
endef

asmobjs=$(addprefix $(dest_obj)/$(asmpref),$(patsubst %S,%o,$(notdir $(asmfile))))
cppobjs=$(addprefix $(dest_obj)/$(cpppref),$(patsubst %cpp,%o,$(notdir $(cppfile))))
cplobjs=$(addprefix $(dest_obj)/$(cplpref),$(patsubst %c,%o,$(notdir $(cplfile))))

.PHONY: all clean
all: $(SYSROOT_CRT0) $(SYSROOT_LIBC)
ifeq ($(cpu),cm7)
asmobjs_pic=$(asmobjs:.o=.pic.o)
cppobjs_pic=$(cppobjs:.o=.pic.o)
cplobjs_pic=$(cplobjs:.o=.pic.o)
all: ${dest_obj}/lib$(arch).so $(SYSROOT_LIBC_PIC)
endif

$(dest_obj):
	mkdir -p $@

$(SYSROOT_USR_LIB):
	mkdir -p $@

# Compile only the declared objects; source prerequisites are supplied by the mappings below.
$(asmobjs) $(cppobjs) $(cplobjs) $(asmobjs_pic) $(cppobjs_pic) $(cplobjs_pic): | $(dest_obj)

${dest_obj}/lib$(arch).a: $(asmobjs) $(cppobjs) $(cplobjs)
	@-rm -f $@
	@echo "AR $(notdir $@)"
	@${AR} -rcs $@ $^

ifeq ($(cpu),cm7)
${dest_obj}/lib$(arch)-pi.a: $(asmobjs_pic) $(cppobjs_pic) $(cplobjs_pic)
	@-rm -f $@
	@echo "AR $(notdir $@)"
	@${AR} -rcs $@ $^

${dest_obj}/lib$(arch).so: $(asmobjs_pic) $(cppobjs_pic) $(cplobjs_pic)
	@-rm -f $@
	@echo "LD $(notdir $@)"
	@${LD} -shared -o $@ $^
endif

# Publish under the sysroot triplet so every consumer links one canonical location;
# the x86 triplet keeps the same crt0.o/libc.a/libc-pic.a names.
$(SYSROOT_CRT0): ${dest_obj}/$(asmpref)$(CRT0_OBJECT) | $(SYSROOT_USR_LIB)
	@echo "CP $(notdir $@)"
	@cp $< $@

$(SYSROOT_LIBC): ${dest_obj}/lib$(arch).a | $(SYSROOT_USR_LIB)
	@echo "CP $(notdir $@)"
	@cp $< $@

ifeq ($(cpu),cm7)
$(SYSROOT_LIBC_PIC): ${dest_obj}/lib$(arch)-pi.a | $(SYSROOT_USR_LIB)
	@echo "CP $(notdir $@)"
	@cp $< $@
endif

$(foreach src,$(asmfile),$(eval $(call gas_to_o,$(src))))
$(foreach src,$(cplfile),$(eval $(call c_to_o,$(src))))
$(foreach src,$(cppfile),$(eval $(call cpp_to_o,$(src))))

# Keep each source first because the compile recipes use $<.
$(asmobjs) $(cppobjs) $(cplobjs) $(asmobjs_pic) $(cppobjs_pic) $(cplobjs_pic): accmlib/accma32.clang.make

clean:
	@-rm -rf $(dest_obj)

$(asmobjs):
	@echo AS $(notdir $<)
	@${CC} -c ${CFLAGS_STA} -o $@ $< -MMD -MF $(patsubst %.o,%.d,$@) -MT $@

ifeq ($(cpu),cm7)
$(asmobjs_pic):
	@echo AS $(notdir $<) DYN
	@${CC} -c ${CFLAGS_PIC} -o $@ $< -MMD -MF $(patsubst %.o,%.d,$@) -MT $@
endif

$(cplobjs):
	@echo CC $(notdir $<)
	@${CC} -c ${CFLAGS_STA} -o $@ $< -MMD -MF $(patsubst %.o,%.d,$@) -MT $@

ifeq ($(cpu),cm7)
$(cplobjs_pic):
	@echo CC $(notdir $<) DYN
	@${CC} -c ${CFLAGS_PIC} -o $@ $< -MMD -MF $(patsubst %.o,%.d,$@) -MT $@
endif

$(cppobjs):
	@echo CX $(notdir $<)
	@${CX} -c ${XFLAGS_STA} -o $@ $< -MMD -MF $(patsubst %.o,%.d,$@) -MT $@

$(dest_obj)/_cx_Cache.o: XFLAGS_STA += -O0
$(dest_obj)/_cx_stream.o: XFLAGS_STA += -O0
$(dest_obj)/_cx_mempool.o: XFLAGS_STA += -O0
$(dest_obj)/_cx_FAT.o: XFLAGS_STA += -O0
$(dest_obj)/_cx_Storage.o: XFLAGS_STA += -O0
$(dest_obj)/_cx_PNG.o: XFLAGS_STA += -O2

ifeq ($(cpu),ca7)
$(dest_obj)/_cx_lib_network.o: XFLAGS_STA += -fno-threadsafe-statics
else
$(dest_obj)/_cx_Cache.pic.o: XFLAGS_PIC += -O0
$(dest_obj)/_cx_lib_network.pic.o: XFLAGS_PIC += -fno-threadsafe-statics
$(dest_obj)/_cx_stream.pic.o: XFLAGS_PIC += -O0
$(dest_obj)/_cx_mempool.pic.o: XFLAGS_PIC += -O0
$(dest_obj)/_cx_FAT.pic.o: XFLAGS_PIC += -O0
$(dest_obj)/_cx_Storage.pic.o: XFLAGS_PIC += -O0
$(dest_obj)/_cx_PNG.pic.o: XFLAGS_PIC += -O2

$(cppobjs_pic):
	@echo CX $(notdir $<) DYN
	@${CX} -c ${XFLAGS_PIC} -o $@ $< -MMD -MF $(patsubst %.o,%.d,$@) -MT $@
endif

-include $(dest_obj)/*.d
endif
