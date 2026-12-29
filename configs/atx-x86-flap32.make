# ASCII Makefile TAB4 LF
# Attribute: Shell(Bash)
# AllAuthor: @dosconio
# ModuTitle: Build for Mecocoa
# Copyright: Dosconio Mecocoa, BCD License Version 3

# ln -s /mnt/hgfs/her /her
uherpath=/her
archdir=$(ubinpath)/I686/mecocoa


iden=mccax86.img
boot=$(ubinpath)/boot-x86.bin
outs=$(archdir)/$(iden)
mnts=/mnt/floppy
mntdir=/mnt/floppy
arch=atx-x86-flap32
flag=-D_MCCA=0x8632 -D_ARC_x86=5 -D_DEBUG 

qemu=qemu-system-i386 # not support ia32e
bochd=C:/Soft/Bochs-2.7/bochsdbg.exe

CXF1=-m32 -mno-red-zone -mno-sse -mno-sse2 -mno-sse3 -mno-ssse3 -mno-sse4
CXF2=-ffreestanding -fno-omit-frame-pointer -fno-stack-protector -fno-pic -fno-exceptions -fno-unwind-tables -fno-builtin -fno-strict-aliasing -ffunction-sections -fdata-sections
CXF=$(CXF1) $(CXF2) -fno-rtti -fno-use-cxa-atexit -static -nostdlib 
CXW=-Wno-builtin-declaration-mismatch -Wno-volatile -Wno-multichar
CX=g++ -I$(uincpath) -Idepends/freetype/source/include -c $(flag) $(CXF) $(CXW) -std=c++2a

ker_mod=$(uobjpath)/mcca-$(arch)/*.o

kernel_excluded_cpp=devdriv/video/video-bochs.cpp devdriv/net/e1000.cpp devdriv/net/lance.cpp devdriv/vmhost/vmci.cpp
cppfile=$(filter-out $(kernel_excluded_cpp),$(wildcard archits/x86and64/*.cpp) $(wildcard mecocoa/*.cpp) $(wildcard devdriv/*.cpp) $(wildcard devdriv/**/*.cpp) $(wildcard devdriv/**/**/*.cpp) $(wildcard depends/*.cpp) $(wildcard depends/loaders/*.cpp) )
cppobjs=$(patsubst %.cpp, $(uobjpath)/mcca-$(arch)/_x_%.o, $(notdir $(cppfile)))
VPATH = $(sort $(dir $(cppfile)))

sudokey=k
elf_kernel=$(archdir)/mcca-$(arch).elf
iso_kernel=$(ubinpath)/mcca.iso

.PHONY: build user check-user install lib accm run clean build_util build_drvs
.DEFAULT_GOAL := build

user: accm
	@$(MAKE) -f configs/$(arch).make build_util build_drvs

check-user:
	@for file in $(addprefix $(uobjpath)/sapp-$(arch)/,init cot chserial ls ribbon) \
		$(addprefix $(ubinpath)/mecocoa/x86/drvs/,video-bochs.elf e1000.elf lance.elf vmci.elf flopdisk.elf) \
		accmlib/sysroot/usr/lib/i686-mcca/libc.so $(ubinpath)/mecocoa/x86/lib/ld-mcca.so; do \
		if [ ! -f "$$file" ]; then \
			echo "Missing user artifact: $$file; run make user arch=$(arch) first."; exit 1; \
		fi; \
	done

build: check-user lib prehost/$(arch)/fatvhd.ignore $(cppobjs)
	@echo "MK $(arch) real16 support"
	aasm prehost/$(arch)/atx-x86.asm        -felf   -o $(uobjpath)/mcca-$(arch)/mcca-$(arch)-elf16.o  -Iinclude/
	aasm prehost/$(arch)/atx-ladder.asm     -felf   -o $(uobjpath)/mcca-$(arch)/mcca-$(arch)-ladder.o -Iinclude/ -D_MCCA=0x8632
	aasm prehost/$(arch)/atx-x86-loader.asm -felf   -o $(uobjpath)/mcca-$(arch)/mcca-$(arch)-elf64.o
	@echo "CX prehost.cpp"
	$(CX) -O2 prehost/prehost.cpp -o $(uobjpath)/mcca-$(arch)/prehost.o
	@echo "CX _auxiliary.cpp"
	$(CX) -O2 prehost/_auxiliary.cpp -o $(uobjpath)/mcca-$(arch)._auxiliary.o
	#
	@echo "CX $(arch).cpp"
	$(CX) -O2 prehost/$(arch)/$(arch).cpp -o $(uobjpath)/mcca-$(arch).kernel.o
	@echo "MK $(arch)"
	$(CX) prehost/$(arch)/grubhead.S -o $(uobjpath)/mcca-$(arch).grub.o
	ld -m elf_i386 -static -nostdlib --gc-sections \
		$(uobjpath)/mcca-$(arch).grub.o \
		$(ker_mod) \
		$(uobjpath)/mcca-$(arch).kernel.o \
		$(uobjpath)/mcca-$(arch)._auxiliary.o \
		-o $(elf_kernel) \
		-L depends/freetype/build -lfreetype \
		-L$(ubinpath) -lm32d \
		-T prehost/$(arch)/$(arch).ld  \
		-Map $(elf_kernel).map
	strip --strip-all $(elf_kernel)

	# ---- Floppy (Outdated) ----

	# --- CD ---
	mkdir -p $(ubinpath)/mecocoa/boot/grub
	mkdir -p $(ubinpath)/mecocoa/x86/apps
	mkdir -p $(ubinpath)/mecocoa/x86/drvs
	mkdir -p $(ubinpath)/mecocoa/demo
	mkdir -p $(ubinpath)/mecocoa/font
	mkdir -p $(ubinpath)/mecocoa/x86/lib
	-rm -f  $(ubinpath)/mecocoa/x86/apps/*
	-rm -rf $(iso_kernel)
	cp configs/x86-series/grub/* $(ubinpath)/mecocoa/boot/grub/
	cp $(elf_kernel) $(ubinpath)/mecocoa/boot/
	cp $(uobjpath)/sapp-$(arch)/*    $(ubinpath)/mecocoa/x86/apps/
	# echo "ようこそ，メココAの世界へ！" | sudo tee "$(ubinpath)/mecocoa/ciallo.txt" > /dev/null
	cp $(ulibpath)/../.picture/phina.head.bmp    $(ubinpath)/mecocoa/demo/
	cp depends/fonts/simsun.ttf                  $(ubinpath)/mecocoa/font/
	cp accmlib/sysroot/usr/lib/i686-mcca/*.so    $(ubinpath)/mecocoa/x86/lib/
	cd $(ubinpath) && grub-mkrescue -o mcca.iso mecocoa

	# --- write out ---
	@echo MK  $(arch) patadisk 0:0
	@echo $(sudokey) | sudo -S kpartx -av $(ubinpath)/fixed2.vhd  >/dev/null # ls /dev/mapper/loop*p* && sudo mkfs.vfat -F 32 -n "DATA" /dev/mapper/loop*p7
	@echo $(sudokey) | sudo -S mkfs.fat -F 32 -n "DATA" /dev/mapper/loop*p7 >/dev/null
	@echo $(sudokey) | sudo -S mount /dev/mapper/loop*p7 $(mnts) #sudo fsck.vfat -v /dev/mapper/loop0p7 # fdisk # blkid
	@echo $(sudokey) | sudo -S cp $(elf_kernel)     $(mnts)/mx86.elf
	@tree $(mnts) -s
	@echo $(sudokey) | sudo -S umount $(mnts)
	@echo $(sudokey) | sudo -S kpartx -dv $(ubinpath)/fixed2.vhd >/dev/null
	#
	@echo
	@echo Run \"make user arch=$(arch)\" to update user artifacts
	@echo "You can now debug in bochs with the command:"
	@echo "  " $(bochd) -f %ubinpath%/I686/mecocoa/bochsrc.bxrc
	@echo "  " bochs -f $(archdir)/bochsrc-lin.bxrc -debugger

ACCM_INCF=-I$(uincpath) -I$(uincpath)/c/API-POSIX
ACCM_LIBS=accm-x86
#[Tool System] gcc clang
TOOLSYS=clang
build_util:
	@make -f subapps/Makefile.$(TOOLSYS).x86 \
		arch=$(arch) \
		uherpath=$(uherpath) \
		uobjpath=$(uobjpath) \
		uincpath=$(uincpath) \
		ulibpath=$(ulibpath) \
		ACCM_INCF="$(ACCM_INCF)" \
		flag="$(flag)" \
		CXF="$(CXF)" \
		CXF2="$(CXF2)" \
		CXW="$(CXW)" \
		ACCM_LIBS="$(ACCM_LIBS)"

build_drvs:
	@make -f devdriv/Makefile.$(TOOLSYS).x86 \
		arch=$(arch) \
		uincpath=$(uincpath) \
		ubinpath=$(ubinpath) \
		DRV=video-bochs \
		SRCS="devdriv/video/video-bochs.cpp" \
		build
	@make -f devdriv/Makefile.$(TOOLSYS).x86 \
		arch=$(arch) \
		uincpath=$(uincpath) \
		ubinpath=$(ubinpath) \
		DRV=e1000 \
		SRCS="devdriv/net/e1000.cpp" \
		build
	@make -f devdriv/Makefile.$(TOOLSYS).x86 \
		arch=$(arch) \
		uincpath=$(uincpath) \
		ubinpath=$(ubinpath) \
		DRV=lance \
		SRCS="devdriv/net/lance.cpp" \
		build
	@make -f devdriv/Makefile.$(TOOLSYS).x86 \
		arch=$(arch) \
		uincpath=$(uincpath) \
		ubinpath=$(ubinpath) \
		DRV=vmci \
		SRCS="devdriv/vmhost/vmci.cpp" \
		build
	@make -f devdriv/Makefile.$(TOOLSYS).x86 \
		arch=$(arch) \
		uincpath=$(uincpath) \
		ubinpath=$(ubinpath) \
		DRV=flopdisk \
		SRCS="devdriv/storage/flopdisk.cpp $(uincpath)/../lib/cpp/Device/Storage/Floppy.cpp $(uincpath)/../lib/cpp/Device/DMA.cpp" \
		build


install:
	@echo $(sudokey) | sudo -S cp $(elf_kernel)     /boot/mx86.elf

lib:
	@echo MK lib for MCCA-x86
	cd $(ulibpath)/.. && make mx86 -j

accm:
	@echo MK lib for ACCM-x86
	@mkdir -p $(uobjpath)/sapp-$(arch)
	make -f accmlib/accmx86.$(TOOLSYS).make

# Repack changed applications without rebuilding or consuming their binaries.
prehost/$(arch)/fatvhd.ignore: $(wildcard $(uobjpath)/sapp-$(arch)/*) $(wildcard depends/cotlabx/init.cot) | check-user
	@echo MK  $(arch) memdisk
	dd if=/dev/zero of=$@ bs=1M count=1
	mkfs.fat -n 'MECOCOA2' -s 2 -f 2 -R 32 -F 32 $@
	@echo $(sudokey) | sudo -S mount -o loop $@ $(mntdir)
	@echo $(sudokey) | sudo -S cp $(uobjpath)/sapp-$(arch)/init $(mntdir)/init
	@echo $(sudokey) | sudo -S cp $(uobjpath)/sapp-$(arch)/cot  $(mntdir)/cot
	@echo $(sudokey) | sudo -S cp $(uobjpath)/sapp-$(arch)/chserial $(mntdir)/chserial
	@if [ -f depends/cotlabx/init.cot ]; then echo $(sudokey) | sudo -S cp depends/cotlabx/init.cot $(mntdir)/init.cot; fi
	# from uni-utils:
	@echo $(sudokey) | sudo -S cp $(uobjpath)/sapp-$(arch)/ls     $(mntdir)/ls
	@echo $(sudokey) | sudo -S cp $(uobjpath)/sapp-$(arch)/ribbon $(mntdir)/ribbon
	@echo $(sudokey) | sudo -S umount $(mntdir)

$(uobjpath)/mcca-$(arch)/_x_memodisk.o: prehost/$(arch)/fatvhd.ignore

qemu_args=-smp 4,cores=2,threads=2 -M pc \
	-cdrom $(iso_kernel) \
	-boot order=d -m 1G\
	-drive format=raw,file=$(outs),if=floppy \
	-drive file=$(ubinpath)/fixed2.vhd,format=vpc,if=none,id=disk0 \
	-device ide-hd,drive=disk0,bus=ide.0,unit=0 \
	-serial stdio\


# [SATA]
#	-device ahci,id=ahci0 \
#   -device ide-hd,drive=disk1,bus=ahci0.0 \
# [PATA]
#	-drive file=$(ubinpath)/fixed2.vhd,format=vpc,if=none,id=disk1 \
# 	-drive file=/home/phina/mcca/disk_pata01.vhd,format=raw,if=none,id=disk1 \
#	-device ide-hd,drive=disk1,bus=ide.0,unit=1 \


run: build run-only
run_qemu_nettap=-netdev tap,id=e1000net,ifname=tap0,script=no,downscript=no \
	-device e1000,netdev=e1000net,mac=52:54:00:12:34:56
run_qemu_tcpserial=-serial tcp:127.0.0.1:4552,server=on,wait=off,nodelay=on
run_qemu_sound_pa=-audiodev pa,id=speaker -machine pcspk-audiodev=speaker \
	-audiodev pa,id=sb16audio
run_qemu_sb16=-device sb16,audiodev=sb16audio,iobase=0x220,irq=5,dma=1,dma16=5

run-only:
	$(qemu) $(qemu_args) $(qemu_extra_args) -enable-kvm -cpu host \
		$(run_qemu_sound_pa) $(run_qemu_sb16) \
		$(run_qemu_tcpserial) \
		$(run_qemu_nettap) \
		|| $(qemu) $(qemu_args) $(qemu_extra_args) -enable-kvm -cpu host \
		$(run_qemu_tcpserial) \
		|| $(qemu) $(qemu_args) $(qemu_extra_args) \
		-audiodev dsound,id=speaker -machine pcspk-audiodev=speaker \
		-audiodev dsound,id=sb16audio \
		$(run_qemu_sb16) $(run_qemu_tcpserial)

clean:
	@echo ---- Mecocoa $(arch) ----#[clearing]
	@-rm $(uobjpath)/mcca-$(arch)/* 1>/dev/null
	@make -f subapps/Makefile.gcc.x86 clean \
		arch=$(arch) \
		uobjpath=$(uobjpath)
clean-app:
	@-rm -r $(uobjpath)/sapp-$(arch)/*

$(uobjpath)/mcca-$(arch)/_x_%.o: %.cpp
	@mkdir $(uobjpath)/mcca-$(arch) -p
	@echo "CX $(notdir $<)"
	@$(CX) $< -o $@ -O0 -MMD -MF $(patsubst %.o,%.d,$@) -MT $@
	@if [ "$(notdir $<)" = "freetype.cpp" ]; then objcopy --rename-section .text=.ext.freetype --rename-section .rodata=.ext.freetype --rename-section .data=.ext.freetype $@; fi

-include $(wildcard $(cppobjs:.o=.d))
