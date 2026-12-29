.PHONY: x86 x64 ac7m-keil ac7m-gcc clean clean-x86 clean-x64 clean-ac7m-keil clean-ac7m-gcc

FREETYPE_MAKEFILE := $(abspath $(lastword $(MAKEFILE_LIST)))
FREETYPE_DIR := $(abspath $(dir $(FREETYPE_MAKEFILE)))
FREETYPE_SOURCE_DIR := $(FREETYPE_DIR)/source
FREETYPE_BUILD_DIR := $(FREETYPE_DIR)/build
REPO_ROOT := $(abspath $(FREETYPE_DIR)/../..)

target_arch ?= x86
uincpath ?= $(REPO_ROOT)/../unisym/inc
uobjpath ?= $(REPO_ROOT)/_obj

ifeq ($(target_arch),x86)
CC = gcc
AR = ar
OBJCOPY = objcopy
MCCA_FLAGS = -D_MCCA=0x8632 -D_ARC_x86=5 -D_DEBUG
ARCH_FLAGS = -m32 -mno-red-zone -mno-sse -mno-sse2 -mno-sse3 -mno-ssse3 -mno-sse4
TARGET = $(FREETYPE_BUILD_DIR)/libfreetype.a
RENAME_SECTIONS = 1
else ifeq ($(target_arch),x64)
X64_PREFIX ?= x86_64-linux-gnu-
CC = $(X64_PREFIX)gcc
AR = ar
OBJCOPY = objcopy
MCCA_FLAGS = -D_MCCA=0x8664 -D_UEFI -D_DEBUG
ARCH_FLAGS = -m64 -mno-red-zone -mno-sse -mno-sse2 -mno-avx -mno-avx2
TARGET = $(FREETYPE_BUILD_DIR)/libfreetype-x64.a
RENAME_SECTIONS = 0
else ifeq ($(target_arch),ac7m-keil)
AC7M_PREFIX ?= arm-none-eabi-
CC = $(AC7M_PREFIX)gcc
AR = $(AC7M_PREFIX)ar
OBJCOPY = $(AC7M_PREFIX)objcopy
MCCA_FLAGS = -D_MCCA=0x1A072032 -D_OPT_ARM32 -D_MCU_STM32H7x -D_HIS_IMPLEMENT -D_DEBUG
ARCH_FLAGS = -mcpu=cortex-m7 -mthumb -mfpu=fpv5-d16 -mfloat-abi=hard -fshort-enums -fshort-wchar \
			 -ffunction-sections -fdata-sections
TARGET = $(FREETYPE_BUILD_DIR)/libfreetype-ac7m-keil.a
RENAME_SECTIONS = 0
else ifeq ($(target_arch),ac7m-gcc)
AC7M_PREFIX ?= arm-none-eabi-
CC = $(AC7M_PREFIX)gcc
AR = $(AC7M_PREFIX)ar
OBJCOPY = $(AC7M_PREFIX)objcopy
MCCA_FLAGS = -D_MCCA=0x1A072032 -D_OPT_ARM32 -D_MCU_STM32H7x -D_HIS_IMPLEMENT -D_DEBUG
ARCH_FLAGS = -mcpu=cortex-m7 -mthumb -mfpu=fpv5-d16 -mfloat-abi=hard -fshort-enums \
			 -ffunction-sections -fdata-sections
TARGET = $(FREETYPE_BUILD_DIR)/libfreetype-ac7m-gcc.a
RENAME_SECTIONS = 0
else
$(error Unsupported target_arch '$(target_arch)'; expected x86, x64, ac7m-keil or ac7m-gcc)
endif

OBJECT_DIR = $(uobjpath)/freetype-$(target_arch)

# Bridge setjmp/longjmp macros and configure FreeType features.
BRIDGE_FLAGS = -DFT2_BUILD_LIBRARY $(MCCA_FLAGS)

# FreeType and Unisym include paths.
INCLUDES = -I$(FREETYPE_SOURCE_DIR)/include \
		   -I$(uincpath) \
		   -I$(uincpath)/c/ISO_IEC_STD

# Freestanding build without host libraries or runtime support.
CFLAGS = $(ARCH_FLAGS) -static -fno-builtin -nostdlib -fno-stack-protector -O2 \
		 -ffreestanding -fno-exceptions -fno-unwind-tables -fno-asynchronous-unwind-tables \
		 $(INCLUDES) $(BRIDGE_FLAGS)

SRCS = $(addprefix $(FREETYPE_SOURCE_DIR)/, \
	src/base/ftsystem.c \
	src/base/ftinit.c \
	src/base/ftdebug.c \
	src/base/ftbase.c \
	src/base/ftbbox.c \
	src/base/ftglyph.c \
	src/base/ftbitmap.c \
	src/base/ftgasp.c \
	src/base/ftstroke.c \
	src/base/ftsynth.c \
	src/base/ftmm.c \
	src/sfnt/sfnt.c \
	src/truetype/truetype.c \
	src/smooth/smooth.c \
	src/raster/raster.c \
	src/autofit/autofit.c \
	src/gzip/ftgzip.c \
	src/psnames/psnames.c)

OBJS = $(patsubst $(FREETYPE_SOURCE_DIR)/%.c,$(OBJECT_DIR)/%.o,$(SRCS))

.PHONY: all clean-one

all: $(TARGET)

$(TARGET): $(OBJS)
	@mkdir -p $(dir $@)
	@echo "AR $@"
	@$(AR) rcs $@ $^
	@if [ "$(RENAME_SECTIONS)" = "1" ]; then \
		$(OBJCOPY) --rename-section .text=.ext.freetype --rename-section .rodata=.ext.freetype --rename-section .data=.ext.freetype $@; \
	fi

$(OBJECT_DIR)/%.o: $(FREETYPE_SOURCE_DIR)/%.c
	@mkdir -p $(dir $@)
	@echo "CC $<"
	@$(CC) $(CFLAGS) -c $< -o $@

clean-one:
	rm -rf $(OBJECT_DIR)
	rm -f $(TARGET)

x86:
	$(MAKE) -f $(FREETYPE_MAKEFILE) target_arch=x86

x64:
	$(MAKE) -f $(FREETYPE_MAKEFILE) target_arch=x64

ac7m-keil:
	$(MAKE) -f $(FREETYPE_MAKEFILE) target_arch=ac7m-keil

ac7m-gcc:
	$(MAKE) -f $(FREETYPE_MAKEFILE) target_arch=ac7m-gcc

clean-x86:
	$(MAKE) -f $(FREETYPE_MAKEFILE) target_arch=x86 clean-one

clean-x64:
	$(MAKE) -f $(FREETYPE_MAKEFILE) target_arch=x64 clean-one

clean-ac7m-keil:
	$(MAKE) -f $(FREETYPE_MAKEFILE) target_arch=ac7m-keil clean-one

clean-ac7m-gcc:
	$(MAKE) -f $(FREETYPE_MAKEFILE) target_arch=ac7m-gcc clean-one

clean: clean-x86 clean-x64 clean-ac7m-keil clean-ac7m-gcc
