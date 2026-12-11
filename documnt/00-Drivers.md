---
dg-publish: true
her-note: false
---

# Driver

## x86/x64

- Bus: **PCI**
- CRT Video (by BIOS)
- Interrupt 8259 **PIC** and **(x2)APIC**
- **KBD** Keyboard and **MOU** PS/2-Mouse
- COMn UART
- **KBD** USB-Keyboard and **MOU** USB-Mouse
- Machine Advanced
	- VMware VMCI
- USB
	- UHCI 1.0
	- EHCI 1.0/2.0
	- xHCI 1.1/2.0/3.0/3.1/3.2




TODO
- USB
	- OHCI 1.0


### Audio

- **Buzzer** PC Speaker
- SB16

### Video

display subsystem: ... -> VTTY/VScreen -> COM/CLI/GUI
├── classic-video
│   ├── UEFI GOP framebuffer
│   └── BIOS VBE linear framebuffer
│
├── bochs-dispi
│   ├── QEMU stdvga
│   ├── QEMU bochs-display
│   ├── Bochs VGA
├── vmware-svga
│   ├── VMware SVGA-II
│   └── VirtualBox VMSVGA


TODO
│
├── virtualbox-vga
│   ├── VBoxVGA
│   └── VBoxSVGA
│
└── future
    ├── virtio-gpu
    ├── QXL
    ├── Intel/AMD/NVIDIA
    └── simple-framebuffer / ACPI-described framebuffer

No Use
├── qemu-ramfb
│   └── fw_cfg configured framebuffer

### Timer

- 8254 **PIT**
- **RTC**
- (x64u only) LAPIC Timer and ACPI PM Timer


### Storage

| 设备/接口       | MBR         | GPT   | 单分区/无分区使用      | 说明                                             |
| ----------- | ----------- | ----- | -------------- | ---------------------------------------------- |
| SD 卡        | 支持          | 支持    | 支持             | 常见为 MBR；大容量卡也可用 GPT                            |
| PATA/IDE 硬盘 | 支持          | 支持    | 支持             | 传统硬盘接口                                         |
| SATA 硬盘/SSD | 支持          | 支持    | 支持             | 现代系统通常使用 GPT                                   |
| SCSI 硬盘     | 支持          | 支持    | 支持             | 取决于操作系统和设备类型                                   |
| NVMe SSD    | 支持          | 支持    | 支持             | NVMe 只是协议，系统将其作为块设备处理                          |
| Floppy 软盘   | 理论上支持，但很少使用 | 基本不使用 | **最常见**        | 通常是无分区表的“超级软盘”，文件系统直接从介质开始                     |
| CD/DVD      | 通常不使用       | 通常不使用 | **通常表现为单个光盘卷** | 一般使用 ISO9660/UDF；启动信息使用 El Torito，不等同于 MBR/GPT |

> ATAPI is CD

- Floppy
- PATA Disk (MBR, GPT, ATAPI) 2:2
- SATA 
	- AHCI (MBR, GPT, ATAPI) 4:30
- SCSI (MBR, GPT, ATAPI) 4:16
	- BusLogic
	- ❌LSI Logic Parallel
	- ❌LSI Logic SAS
- NVMe (MBR, GPT) 4:64

Filesys
- FAT 12/16/32

TODO:
- SAS(including SATA)

### Network

- E1000
- AMD Lance


## RV qemuvirt

- 【!TREE】UART

