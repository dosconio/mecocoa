# ASCII Makefile TAB4 LF
# Attribute: Shell(Bash) Dest(atx-x64-uefi64){Arch(AMD64), BITS(64)}
# AllAuthor: @ArinaMgk (Phina.net)
# ModuTitle: Build for Mecocoa
# Copyright: Dosconio Mecocoa, BCD License Version 3

arch?=atx-x64-uefi64

MKDIR = mkdir -p
RM = rm -rf

# (GNU)
GPREF   = x86_64-linux-gnu-
CFLAGS += -nostdlib -fno-builtin -z norelro
CFLAGS += --static -mno-red-zone -m64  -mno-sse -mno-sse2 -mno-avx -mno-avx2
# -msoft-float
CFLAGS += -I$(uincpath) -D_MCCA=0x8664 -D_UEFI -D_DEBUG
CFLAGS += -Idepends/freetype/source/include
CFLAGS += -fno-strict-aliasing -fno-exceptions -fno-stack-protector -ffreestanding
CFLAGS += -Wextra -Wno-multichar
XFLAGS  = $(CFLAGS) -fno-rtti -fno-use-cxa-atexit
G_DBG   = gdb-multiarch
CC      = ${GPREF}gcc -O2
CX      = ${GPREF}g++ -O2 -std=c++23
OBJCOPY = ${GPREF}objcopy
OBJDUMP = ${GPREF}objdump

# (QEMU)
QARCH  = x86_64
QEMU   = qemu-system-$(QARCH)
QBOARD = atx
QFLAGS = -drive file=$(ubinpath)/AMD64/OVMF/OVMF_CODE.fd,format=raw,if=pflash -drive file=$(ubinpath)/AMD64/OVMF/OVMF_VARS.fd,format=raw,if=pflash # UEFI

#
LDFILE  = prehost/$(arch)/$(arch).ld
LDFLAGS = -T $(LDFILE)
FREETYPE_X64_LIB = depends/freetype/build/libfreetype-x64.a


archdir=$(ubinpath)/AMD64/mecocoa

#
asmfile=prehost/$(arch)/atx-x64.asm\
	$(ulibpath)/asm/x64/task.asm \
	$(ulibpath)/asm/x64/jump.asm \
	$(ulibpath)/asm/x64/cpuid.asm \
	$(ulibpath)/asm/x64/sysman.asm \
	$(ulibpath)/asm/x64/inst/ioport.asm \
	$(ulibpath)/asm/x64/inst/manage.asm \
	$(ulibpath)/asm/x64/inst/interrupt.asm \
	$(ulibpath)/asm/x64/interrupt/ruptable.asm \
	

cppfile=\
	$(wildcard archits/x86and64/*.cpp) \
	depends/loaders/from-grub.cpp \
	depends/loaders/from-uefi.cpp \
	prehost/prehost.cpp \
	$(ulibpath)/cpp/color.cpp \
	$(ulibpath)/cpp/Witch/Form.cpp \
	$(ulibpath)/cpp/Witch/_TextChrome.cpp \
	$(ulibpath)/cpp/Datype/Charset/Unicode.cpp \
	\
	$(ulibpath)/cpp/Device/GPIO.cpp $(wildcard $(ulibpath)/cpp/Device/GPIO/*.cpp) \
	$(ulibpath)/cpp/Device/Cache.cpp \
	$(ulibpath)/cpp/Device/Bus/PCI.cpp \
	$(ulibpath)/cpp/Device/Bus/Serial/IIC-DesignWare.cpp \
	$(ulibpath)/cpp/Device/Bus/Serial/IIC-HID.cpp \
	$(ulibpath)/cpp/Device/HID/HID-Report.cpp \
	$(ulibpath)/cpp/Device/HID/HID-ALPS.cpp \
	$(ulibpath)/cpp/Device/Bus/ISA.cpp \
	$(ulibpath)/cpp/Device/Keyboard.cpp \
	$(ulibpath)/cpp/Device/DMA.cpp \
	$(ulibpath)/cpp/Device/Timer.cpp \
	$(ulibpath)/cpp/Device/Mouse.cpp \
	$(ulibpath)/cpp/Device/Touch.cpp \
	$(ulibpath)/cpp/Device/Audio/SoundBlaster.cpp \
	$(ulibpath)/cpp/Device/Video/Bochs-GrafAda.cpp \
	$(ulibpath)/cpp/Device/Video/VMware-SVGA.cpp \
	$(ulibpath)/cpp/Device/Video-VCI.cpp \
	$(ulibpath)/cpp/Device/Storage/Harddisk-SATA.cpp\
	$(ulibpath)/cpp/Device/Storage/Harddisk-NVMe.cpp\
	$(ulibpath)/cpp/Device/Storage/Harddisk.cpp \
	$(ulibpath)/cpp/Device/Storage/Harddisk-PATA.cpp \
	$(ulibpath)/cpp/Device/Storage/Harddisk-SCSI.cpp \
	$(ulibpath)/cpp/Device/Storage/SCSI/BusLogic.cpp \
	$(ulibpath)/cpp/Device/Storage/SCSI/LsiLogic-Para.cpp \
	$(ulibpath)/cpp/Device/Storage/SCSI/LsiLogic-SAS.cpp \
	$(ulibpath)/cpp/Device/Storage/xCD-SCSI.cpp \
	$(ulibpath)/cpp/Device/Storage/xCD.cpp \
	$(ulibpath)/cpp/Device/ACPI.cpp $(wildcard $(ulibpath)/cpp/Device/ACPI/*.cpp) \
	$(wildcard $(ulibpath)/cpp/Device/USB/*.cpp) $(wildcard $(ulibpath)/cpp/Device/USB/xHCI/*.cpp) $(wildcard $(ulibpath)/cpp/Device/USB/uHCI/*.cpp) $(wildcard $(ulibpath)/cpp/Device/USB/eHCI/*.cpp) \
	$(wildcard $(ulibpath)/cpp/System/Network/Layer/*/*.cpp) \
	\
	$(ulibpath)/cpp/Device/Video.cpp $(ulibpath)/cpp/Device/Video-VideoConsole2.cpp \
	$(ulibpath)/cpp/System/Audiosys/AudioManager.cpp \
	$(ulibpath)/cpp/System/Picture.cpp \
	depends/freetype.cpp \
	depends/cotlabx.cpp \
	depends/desktop.cpp \

cplfile=\
	$(ulibpath)/c/error.c \
	$(ulibpath)/c/driver/i8259A.c \
	$(ulibpath)/c/driver/keyboard.c \
	$(ulibpath)/c/data/font/font-8x5.c \
	$(ulibpath)/c/data/font/font-16x8.c \
	$(ulibpath)/c/driver/toki/rtclock.c \

cppfile+=$(wildcard devdriv/**/**/*.cpp)
include Makefile.inc

elf_kernel=mcca-$(arch).elf

mntdir=/mnt/floppy
clang=clang-14
sudokey=k
uherpath=/her
loader=$(ubinpath)/AMD64/loader.efi

.PHONY : build user accm build_util build_drvs
build: clean $(archdir)/kdiskx64.fat $(ubinpath)/$(arch).img $(FREETYPE_X64_LIB) $(asmobjs) $(cppobjs) $(cplobjs)
	@echo MK $(elf_kernel)
	$(CX) $(XFLAGS) \
		-T prehost/$(arch)/$(arch).ld -o $(ubinpath)/$(elf_kernel) \
		-Wl,-Map=$(ubinpath)/$(elf_kernel).map \
		prehost/$(arch)/$(arch).cpp \
		$(uobjpath)/mcca-$(arch)/*.o \
		$(FREETYPE_X64_LIB) \
	# OUTDATED # prehost/$(arch)/script-adapt.sh ~/_obj/$(elf_kernel) $(ubinpath)/$(elf_kernel)
	${MKDIR} $(ubinpath)/mecocoa/x64/{apps,drvs,lib}
	cp $(uobjpath)/sapp-$(arch)/* $(ubinpath)/mecocoa/x64/apps/
	@echo $(sudokey) | sudo -S mkdir -p $(mntdir)
	@echo $(sudokey) | sudo -S mount -o loop $(archdir)/kdiskx64.fat $(mntdir)
	#
	@echo $(sudokey) | sudo -S cp $(uobjpath)/sapp-$(arch)/*    $(mntdir)/
	@if [ -f depends/cotlabx/init.cot ]; then echo $(sudokey) | sudo -S cp depends/cotlabx/init.cot $(mntdir)/init.cot; fi
# 	tree $(mntdir)
	@echo $(sudokey) | sudo -S umount $(mntdir)
	@echo $(sudokey) | sudo -S mount -o loop $(ubinpath)/$(arch).img $(mntdir)
	@echo $(sudokey) | sudo -S mkdir -p $(mntdir)/EFI/BOOT
	@echo $(sudokey) | sudo -S cp $(loader) $(mntdir)/EFI/BOOT/BOOTX64.EFI
	@echo $(sudokey) | sudo -S cp $(ubinpath)/$(elf_kernel) $(mntdir)/kernel.elf
	@echo $(sudokey) | sudo -S cp $(archdir)/kdiskx64.fat $(mntdir)/
# 	tree $(mntdir)
	@echo $(sudokey) | sudo -S umount $(mntdir)
	# update
	qemu-img convert -f raw -O vpc $(ubinpath)/$(arch).img $(ubinpath)/$(arch).vhd

user: accm
	@mkdir -p $(uobjpath)/sapp-$(arch)
	@$(MAKE) -f configs/$(arch).make build_util build_drvs

accm:
	@echo MK lib for ACCM-x64
	make -f accmlib/accmx64.clang.make

$(archdir)/kdiskx64.fat:
	dd if=/dev/zero of=$@ bs=1M count=32
	mkfs.fat -n 'MECOCOA2' -s 2 -f 2 -R 32 -F 32 $@

$(ubinpath)/$(arch).img: $(loader)
	@echo MK DISK IMAGE
	qemu-img create -f raw $@ 100M > /dev/null
	mkfs.fat -n 'MECOCOA ' -s 2 -f 2 -R 32 -F 32 $@ > /dev/null

ACCM_INCF=-I$(uincpath) -Iaccmlib/sysroot/usr/include -I$(uincpath)/c/API-POSIX
ACCM_LIBS=accm-x64
#[Tool System] gcc clang
TOOLSYS=clang
build_util:
	@make -f subapps/Makefile.$(TOOLSYS).x64 \
		arch=$(arch) \
		uherpath=$(uherpath) \
		uobjpath=$(uobjpath) \
		uincpath=$(uincpath) \
		ulibpath=$(ulibpath) \
		ACCM_INCF="$(ACCM_INCF)" \
		CFLAGS="$(CFLAGS)" \
		XFLAGS="$(XFLAGS)" \
		ACCM_LIBS="$(ACCM_LIBS)"

build_drvs:
	@make -f devdriv/Makefile.$(TOOLSYS).x64 \
		arch=$(arch) \
		DRV=video-bochs \
		SRCS="devdriv/video/video-bochs.cpp" \
		build
	@make -f devdriv/Makefile.$(TOOLSYS).x64 \
		arch=$(arch) \
		DRV=e1000 \
		SRCS="devdriv/net/e1000.cpp" \
		build
	@make -f devdriv/Makefile.$(TOOLSYS).x64 \
		arch=$(arch) \
		DRV=lance \
		SRCS="devdriv/net/lance.cpp" \
		build
	@make -f devdriv/Makefile.$(TOOLSYS).x64 \
		arch=$(arch) \
		DRV=vmci \
		SRCS="devdriv/vmhost/vmci.cpp" \
		build
	@make -f devdriv/Makefile.$(TOOLSYS).x64 \
		arch=$(arch) \
		uincpath=$(uincpath) \
		ubinpath=$(ubinpath) \
		DRV=flopdisk \
		SRCS="devdriv/storage/flopdisk.cpp $(ulibpath)/cpp/Device/Storage/Floppy.cpp $(ulibpath)/cpp/Device/DMA.cpp" \
		build
# (ASM TEMPLATE)
#	echo MK a
#	aasm subapps/_hello/asm/helloa-x64.asm -felf64 -o subapps/_hello/asm/helloa-x64.o
#	ld   -s -m elf_x86_64 -o $(uobjpath)/sapp-$(arch)/a subapps/_hello/asm/helloa-x64.o -Ttext-segment=0x10000 -e main

iso_kernel=$(ubinpath)/mcca.iso

# $(iso_kernel):
build_iso:
	-rm -rf $(iso_kernel)
	cp $(ubinpath)/$(elf_kernel) $(ubinpath)/mecocoa/boot/
	cp $(archdir)/kdiskx64.fat    $(ubinpath)/mecocoa/kdiskx64.fat
	cd $(ubinpath) && sudo -S grub-mkrescue -o mcca.iso mecocoa

edkdir=/home/$(USER)/soft/edk2
$(loader): prehost/$(arch)/$(arch).loader/loader.c prehost/$(arch)/$(arch).loader/loader-graph.h prehost/$(arch)/$(arch).loader/Loader.inf prehost/$(arch)/$(arch).loader.cfg
	@echo MK $(arch) loader
	mkdir -p $(edkdir)/MccaLoaderPkg
	cp prehost/$(arch)/$(arch).loader/*    $(edkdir)/MccaLoaderPkg/
	cp prehost/$(arch)/$(arch).loader.cfg  $(edkdir)/Conf/target.txt
	cd $(edkdir) && bash $(ulibpath)/../../mecocoa/prehost/$(arch)/$(arch).loader/build.sh
	cp $(edkdir)/Build/MccaLoaderX64/DEBUG_CLANGDWARF/X64/Loader.efi $@


.PHONY : run run-only
qemu_args=\
	-drive if=pflash,format=raw,readonly=on,file=$(ubinpath)/AMD64/OVMF/OVMF_CODE.fd \
	-drive if=pflash,format=raw,file=$(ubinpath)/AMD64/OVMF/OVMF_VARS.fd \
	-drive if=none,id=bootdisk,media=disk,format=raw,file=$(ubinpath)/$(arch).img \
	-device ide-hd,drive=bootdisk,bus=ide.0,unit=0,bootindex=0 \
	-device nec-usb-xhci,id=xhci \
	-device usb-hub,id=hub0,bus=xhci.0,port=1 \
	-device usb-mouse,id=mouse0,bus=xhci.0,port=1.1 \
	-device usb-kbd,id=kbd0,bus=xhci.0,port=1.2 \
	-serial mon:stdio \
	-drive if=none,id=usbdisk,file=$(uobjpath)/../ehci-stage7.img,format=raw \
	-device usb-ehci,id=ehci \
	-device usb-storage,id=storage0,bus=ehci.0,port=1,drive=usbdisk \
	-drive if=none,id=cdrom0,media=cdrom,format=raw,readonly=on,file=$(iso_kernel) \
	-device ich9-ahci,id=ahci0 \
	-device ide-cd,drive=cdrom0,bus=ahci0.0,unit=0,bootindex=1 \

# 	-no-reboot -no-shutdown  \

# -device usb-mouse,id=mouse0 \
# -device usb-kbd,id=kbd0 \

# -device usb-hub,id=hub0,bus=xhci.0,port=1 \
# -device usb-mouse,id=mouse0,bus=xhci.0,port=1.1 \
# -device usb-kbd,id=kbd0,bus=xhci.0,port=1.2 \
# ---- 
# device_del mouse0
# device_del kbd0
# device_add usb-mouse,id=mouse0,bus=xhci.0
#   device_add usb-mouse,id=mouse0,bus=xhci.0,port=1.1
# device_add usb-kbd,id=kbd0,bus=xhci.0
# ----
# -device piix3-usb-uhci,id=uhci
# -device usb-kbd,id=kbd0,bus=uhci.0,port=1
# ----
# -drive if=none,id=usbdisk,file=/mnt/hgfs/tmp/ehci-stage7.img,format=raw
# -device usb-ehci,id=ehci
# -device usb-storage,id=storage0,bus=ehci.0,port=1,drive=usbdisk
# ----
# -audiodev pa,id=sb16audio \
# -device sb16,audiodev=sb16audio,iobase=0x220,irq=5,dma=1,dma16=5 \


run: build build_iso
	@echo [ running] MCCA for $(arch)
	@${QEMU} $(qemu_args) $(qemu_extra_args) -m 512M -enable-kvm -cpu host || ${QEMU} $(qemu_args) $(qemu_extra_args) -m 512M
	@echo
	@echo 'Mount the image:' 
	@echo '  mount -o loop $(ubinpath)/$(arch).img $(mntdir)'
	@echo $(sudokey) | sudo -S mount -o loop $(ubinpath)/$(arch).img $(mntdir)
	tree $(mntdir)
	@echo $(sudokey) | sudo -S umount $(mntdir)
	@echo
run-only:
	@${QEMU} $(qemu_args) $(qemu_extra_args) -m 512M -enable-kvm -cpu host || ${QEMU} $(qemu_args) $(qemu_extra_args) -m 512M

#{TODO} debug

.PHONY : clean
clean:
	@echo ---- Mecocoa $(arch) ----#[clearing]
# 	${RM} $(uobjpath)/mcca-$(arch)/*
	${RM} $(archdir)/kdiskx64.fat
	${RM} $(ubinpath)/$(arch).img
	@${MKDIR} $(uobjpath)/mcca-$(arch)

_ae_%.o:
	echo AS $(notdir $<)
	aasm -f elf64      -o $@ $< -D_MCCA=0x8664 -D_UEFI -MD $(patsubst %.o,%.d,$@)

_c_%.o:
	echo CC $(notdir $<)
	${CC} ${CFLAGS} -c -o $@ $< -MMD -MF $(patsubst %.o,%.d,$@) -MT $@

_cc_%.o:
	echo CC $(notdir $<)
	${CC} ${CFLAGS} -c -o $@ $< -MMD -MF $(patsubst %.o,%.d,$@) -MT $@

_x_%.o:
	echo CX $(notdir $<)
	${CX} ${XFLAGS} -c -o $@ $< -MMD -MF $(patsubst %.o,%.d,$@) -MT $@

_cx_%.o:
	echo CX $(notdir $<)
	${CX} ${XFLAGS} -c -o $@ $< -MMD -MF $(patsubst %.o,%.d,$@) -MT $@

-include $(wildcard $(asmobjs:.o=.d) $(gasobjs:.o=.d) $(cppobjs:.o=.d) $(cplobjs:.o=.d))
