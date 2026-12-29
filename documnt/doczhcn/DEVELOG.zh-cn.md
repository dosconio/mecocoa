## 2026-12-29

- 21:00（UTC+8） Cortex-A7 接入从系统运行根目录 `ac7/apps/cot` 加载用户 ELF：加入 A-profile ELF 分支、独立短描述 TTBR0 页表与用户栈映射，首轮采用加载时复制 PT_LOAD 页面，待 SD 挂载完成后启动 cot。

## 2026-12-11

- 统一 x86/x64、STM32H7 与 RISC-V 串口输入经 `SerialObject::Receive()` 按 `SerialType` 处理；不新增 RX 队列或串口事件。

## 2026-12-10

- 以 `SerialObject` 统一 x86 串口与 STM32H7 串口的角色和 Terminal 输入接入；显式设置默认 VTTY 并禁止 Distributed 串口成为默认终端；无默认终端时不创建 `/dev/tty` 描述符，非法标准描述符返回 `EBADF`。

## 2026-12-09

- 22:53（UTC+8）文件参数大小与偏移扩展为 64 位。

- 12:07（UTC+8）H750 新增 W5500 MACRAW 网卡驱动，通过 SPI 收发以太网帧并接入现有网络栈。

## 2026-12-08

- 22:19（UTC+8）补齐 FILE 文件扩展中的截断、访问检查和目录相对操作；统一文件映射登记，接入截断撤销、EOF 故障分类及映射生命周期维护。

- 11:25（UTC+8）STM32H7 音频配置分离 SAI 协议与 codec 控制模式

## 2026-12-04

- 软硬链接

## 2026-11-29

- 20:06（UTC+8）软 I²C 总线节点持有共享运行时与互斥锁

- 11:09（UTC+8）Mecocoa DHCP 接入 UniSYM 公共客户端，替换私有重试、续租和重绑定流程。

## 2026-11-28

- 21:46（UTC+8）testtcp 的 HTTP GET/HEAD 接入公共 HTTPObject。

- 17:33（UTC+8）统一 IPv4 请求编号并提供连接状态读取；TCPObject 接管接收流、乱序缓存、发送队列及累计 ACK，Mecocoa 复用公共实现及 TCP 组包、MSS 读取和序列窗口检查；补齐供裸机使用的基础握手、窗口、超时重传及正常关闭运行入口。

- 15:40（UTC+8）`ribbon` 右下角托盘新增网络状态模块 `subapps/ribbon/network.cpp`，提供内联彩色点阵双显示器/无线/环回图标（平台无网络栈时自动隐藏，支持收发帧亮灯与断连叉号指示）及多网卡状态浮窗（`<` `>` 切换接口、链路状态/IPv4/掩码/网关/DNS/MAC 详情卡片、局部刷新的 TX/RX 实时帧统计与一键 DHCP 刷新租约）。

- 14:37（UTC+8）IPv4 主动发送接入 UniSYM 公共 IPv4Object 与 ARP 邻居缓存，替换 Mecocoa 私有 ARP 状态机及 UDP 待发队列；UDP、TCP 和本地投递共用路由与待发处理，按系统计数频率转换为带余数的单调毫秒，复用网络服务定时消息。

- 11:20（UTC+8）UDP 接收队列抽取到 UniSYM，Mecocoa inbox 复用公共队列并保留端口复用、等待唤醒及统计；补齐 UDPObject 入站、接收和状态清理，完善长度检查及空数据报结果语义，同步 socket 错误映射、队列释放和满队列处理。

## 2026-11-26

- 21:01（UTC+8）STM32H7 音频服务启动时等待板级 I2C 控制总线并主动探测配置的 Codec，将识别到的 ES8388/WM8978 注册为现有总线的子设备；总线未就绪时有限延后，播放路径保留探测兜底。

- 18:53（UTC+8）STM32H7 SAI1 增加 44.1 kHz U8 立体声到 16 位 I2S 的 DMA 双缓冲播放后端，按 stream 分派 DMA 完成与错误回调；H743 为音频 DMA 保留 D2 SRAM 并注册音频卡。

## 2026-11-25

- 22:37（UTC+8）设备树新增 DMA stream 身份与 DMA route 双向关系，显示 SAI TX/RX 绑定的控制器、stream、request 及 stream 使用者。
- 19:55（UTC+8）新增 STM32H7 SAI 平台设备注册；H743 按配置启用 SAI1 与 DMA1，H750 保留驱动入口但不启用 SAI。
- 18:29（UTC+8）STM32H7 普通 DMA 接入设备树
- 12:46（UTC+8）`ribbon` 右下角托盘新增内联彩色点阵喇叭图标与音量控制弹窗（多语言标题/静音切换、松手发送 `AudioMsg::SET_VOLUME`，无 `Task_Audio_Serv` 时自动隐藏喇叭图标）。

## 2026-11-24

- 22:15（UTC+8）STM32H7 RTC 按板级 LSE 配置初始化并登记完整 MMIO 与 RCC 状态，接入 Systime 日期时间读写及无有效系统时间时的启动同步；初版不启用 RTC 中断。

- 15:03（UTC+8）Systime 实现独立系统日期时间，复用 timeval_t 保存 UTC 时间戳，支持固定时区配置、日期读写、设备导入及写回、有效性和来源查询；系统嘀嗒以余数累计推进时间，读取使用原生宽度原子一致快照，设备同步保留引用并防止覆盖并发手动设置，复用现有公历换算并校验年份和微秒范围；TIME 保持单 unit 输入，新增 UTC 秒数、有效性和固定偏移读取，秒数按原生位宽截断；用户库与 ribbon 读取系统日期，统一挂载入口使用无捕获 lambda 向所有文件系统提供时间源，由各后端处理格式和范围；不增加启动同步或 Kconfig 配置。

- 13:46（UTC+8）Systime 在 Devsman 设备节点上附加时间能力，增加日期源选择、优先级回退、计数读取及回调期间的卸载保护；接入 x86/x64 CMOS 日期时间和 PIT、LAPIC、STM32H7 SysTick、RISC-V CLINT 系统嘀嗒，CLINT 同时提供原始计数；CMOS 使用有界一致快照并校验日期，日期系统调用、FAT 时间源及系统信息统一经 Systime 读取；ribbon 统一在日期换算前检查原始日期/时间系统调用的失败值，无日期源时显示 0/0/0 0:0:0，阻止失败值进入日期及农历换算。

- 10:47（UTC+8）datime_t.year 统一保存完整公历年份，接通 Unisym FAT、ISO9660/UDF 与 STM32 RTC 的年份换算，Mecocoa 文件系统时间源直接提供完整年份，stat 转换到 struct tm 时减去 1900，同步文件属性接口注释。

## 2026-11-23

- 15:30（UTC+8）FreeType 独立构建增加 ac7m 目标，使用 Cortex-M7 Thumb、FPv5-D16 hard-float ABI 生成按函数和数据拆分 ELF section 的静态库；分别提供适配 Keil 2-byte `wchar_t` 的 `libfreetype-ac7m.a` 与适配 GCC 4-byte `wchar_t` 的 `libfreetype-ac7m-gcc.a` 及清理入口，H7 GNU 构建使用 GCC 版本以保持对象 ABI 一致。

## 2026-11-22

- 13:32（UTC+8）H750 Fanke 外部 QSPI 构建接入 Mecocoa/RTOS 核心、GCC 上下文切换和 SysTick 包装入口；板级单 LED 纳入 GPIO 配置，并按参考工程接入 Bank1、32 位、32 MiB SDRAM 的完整 FMC 引脚、时序和初始化参数；未接入的图形/LTDC 与 USB OTG/MSC 暂由板级空实现闭合链接，保持 H743 SDRAM 路径不变。

- 10:53（UTC+8）ribbon 开始菜单第 3 项增加“终端”按钮以拉起新终端窗口。

## 2026-11-20

- 14:07（UTC+8）接通 NoMMU 的现有 EXEC/WAIT：flat-PIE 子进程复制 argv/envp、构造 M-profile 初始帧并返回 pid，退出后接入等待唤醒和僵尸回收。EXEC 启动时复制调用者的标准描述符；STM32H7 子程序构建加入 COTLAB、ls、echo 和 cat，Shell 预建管道并逐段设置标准输入、输出和错误，支持外部命令管道及 `<`、`>`、`>>`、`2>`，启动后统一 WAIT 回收；ARM NoMMU 子程序构建自动定位 COTLAB 源码并链接 Cortex-M7 hard-float 运行库，ac7m 使用统一架构运行目录和 PATH，存储就绪后启动 ribbon 和 cot；系统输出串口由 cot 接管时隐藏应用装载、退出、清理和释放的生命周期 INFO，GPIO LED 设备兼容二进制及带空白的文本 0/1 写入，LED/KEY 状态读取返回带换行的 ASCII 状态且 DeviceNode 字符设备保留 EOF 语义，串口 Ctrl+C 在任务上下文中中断前台程序。补齐 x86 用户态音频服务 IPC 白名单，HostMusic/HostVideo 检查收发结果，发送失败立即报错且不再接收，接收及服务错误输出消息类型、目标和错误码；视频启动/写音频失败向上返回，暂停/恢复失败保持状态与计时，不改变公共 syscall 和 syscomm 接口。

- 11:48（UTC+8）MOVE 接入同挂载覆盖改名，VFS 检查类型、空目录、双方 sticky 及挂载保护，提交后更新目录树并延迟回收旧目标。FAT 保留目标名字/LFN，目录项替换、源删除和父链接共用块恢复；RootFs 同步保留旧 inode，proper 增加 handle 比较以合并 FAT 大小写缓存别名；同步 loader 桩与中文规则，fileop 增加可选覆盖回归入口，并在 x86 Clang 子程序清单接入 test_fileop，MMU/noMMU 共用流程，无新增 syscall。

- 10:54（UTC+8）FilesysTrait 增加不可自动清除的写故障状态；公共 BlockChangeSet 按阶段暂存块修改，提交失败逆序恢复并报告恢复失败。FAT 改名、创建、unlink/rmdir 和 FAT 项多副本更新接入恢复，提交后更新 handle，簇回收保持分段；补齐写入与截断错误检查，VFS、共享映射授权及脏页回写拒绝故障后的修改。MMU/noMMU 共用后端，不增加虚函数或 syscall。修正多架构对象命名：Mecocoa 使用 _c_/_x_，Unisym 保持 _cc_/_cx_，依赖同步新对象名且仅包含已存在的 .d 文件，保留原有通配符链接方式，避免 HGFS 大小写冲突。

## 2026-11-19

- 22:24（UTC+8）PATA 探测检查复位和选盘的忙状态超时，等待设备状态可用，并对 IDE0:0 增加一次重试和失败诊断。

- 21:35（UTC+8）FilesysTrait 通过 proper 命令和非虚包装统一目录只读检查，FAT、RootFs 的 rmdir 复用判空；公共静态辅助方法统一 FAT、ISO/UDF、RootFs、DevFs 和设备树的枚举输出及分页计数，保留后端游标与既有删除规则，不增加虚函数或 syscall。

- 20:19（UTC+8）DELF 第二参数接通 rmdir，保留普通文件删除返回约定；VFS、RootFs/FAT 支持空目录删除及挂载、权限和 sticky 保护。cwd 和目录 fd 保留原 inode，最后引用释放时串行回收；FAT 增加可靠判空、簇链读取和写入错误检查，rm 接入目录删除，更新接口和简短用户说明。

- 16:37（UTC+8）STM32H7 GPIO 驱动按板级配置登记 LED/KEY 子设备及 `/dev/ledN`、`/dev/keyN` 别名；LED 提供单字节逻辑亮灭读写，按键提供有效电平归一化读取，设备节点只登记物理 GPIO 资源。H743 板号、Up/Down 按键中断实现及注册迁入板级源文件，故障闪灯保留直接 GPIO 旁路。

- 15:41（UTC+8）线程定时器增加共享生命周期状态，退出时原子关闭，Devsman 延后清理唤醒和驱动消息定时器及其重试队列；清理通知失败保留请求并重试，补齐状态析构和线程分配失败处理，沿用现有驱动定时器 ABI。

- 12:40（UTC+8）VFS 删除和改名增加 sticky 目录属主检查，普通父目录权限检查保持有效；MOVE 拒绝时返回 EPERM，Remove 保留 bool 返回约定，MMU/noMMU 共用规则。补充接口注释和简短用户说明。

- 11:51（UTC+8）接通 MOVE、Fileman RENAME、libc rename 和 mv，调用者按实际发送线程授权；VFS 返回明确错误码并保留同挂载不覆盖规则。同步 syscall 表、RISC-V 分派、x86/x64/RISC-V 信号返回固定编号及接口表，临时路径改用堆缓冲；FILESYS 仅保留改名规则与支持范围。

- 10:51（UTC+8）进程凭据增加 Vector 与只读 SharedPtr 保存的动态附加组，USER 追加组查询和替换操作，用户库接通 getgroups/setgroups/initgroups/getgrouplist 及 gr_mem；su 原子替换账户 UID/GID 和组集合，fork/EXEC 继承，EXET 保留。VFS 权限、chown 与 chmod setgid 检查统一匹配主组及附加组，id 显示完整组列表；内置 shared 组供 user 使用，同步中文接口、权限与手动检查文档。

## 2026-11-18

- 22:38（UTC+8）FilesysTrait::create 收拢为 FilesysCreateParameter，handler 输入父目录句柄并在成功时返回新对象句柄，linkdest/attributes 保留输入用途，exinfo 放最后作为通用扩展。迁移 VFS、FAT、ISO/UDF、RootFs、DevFs、设备树及 x86 loader FAT 桩；FAT 预分配结果句柄并在失败时释放，保持失败时输入 handler 不变。同步 FILESYS 文档，syscall ABI 不变。

- 21:21（UTC+8）创建链路接通 open/mkdir 的 mode、进程 umask 及 UID/GID，fork/EXEC 继承掩码、EXET 保留；FilesysTrait 创建接口增加初始属性，RootFs 支持内存文件/目录创建及 inode 生命周期内的数据读写、截断、unlink 和 VFS 改名，FAT 保留挂载合成权限。COTLAB 增加 umask 内建命令，迁移重定向、fopen、cp/mv 等创建调用，中文文档补充支持范围与待运行验证项。

- 20:46（UTC+8）Unisym ls 长格式接入用户名和组名查询，未知身份及查询失败回退为数字，复用堆缓冲避免增加大块栈变量；chown 支持名称、数字混用和仅修改属组，完整解析后再修改目标文件，保留数字范围、多路径及原有内核授权。同步中文文件系统与用户管理文档。

- 19:03（UTC+8）新增 Userman 头文件及内置 root/user 账户与组，固定原型密码 p；进程凭据改为私有保存，经统一接口读取、继承、设置与认证切换。USER 追加查询和当前进程身份切换 ABI，用户库补充 pwd/grp 可重入查询及 id/whoami/su 命令。关机重启增加 root 授权，noMMU 的未实现 EXEC/EXET 明确返回 ENOSYS，中文用户管理文档补充接口、使用方式与平台范围。

- 18:36（UTC+8）STM32H7 板级时钟配置改用显式供电和电压档位，H743 选择 LDO 与 Scale 1；公共时钟初始化现可通过 Unisym 的供电及 Scale 0 状态转换接口支持 H750 超频档位。

- 18:16（UTC+8）H743 OpenEdv 的 GCC 构建入口迁入板级目录，可直接在该目录构建；板级目录加入头文件搜索路径，并补充 Unisym、环境变量及 Mecocoa 配置准备步骤。

- 15:38（UTC+8）PROP 接入 chmod/fchmod/chown/fchown，VFS 统一检查属主、root、只读挂载和后端能力，并在设置成功后更新 inode。路径授权和 stat 合并 permit 原生权限，FAT 部分写权限限制保留挂载默认值。Unisym chmod/chown 命令接入八进制 mode、数字 UID/GID、多路径处理和错误输出，中文文件系统文档补充用法与支持范围。

- 15:05（UTC+8）共享 FilesysTrait 增加 permit 原生权限 get/set 接口，结果包含有效字段、mode 位掩码和错误状态。FAT 接入普通文件只读属性读写，UDF 接入磁盘 UID/GID/mode 读取；RootFs 接入内存权限读写，ISO9660、DevFs 和设备树明确返回当前支持范围。中文 FILESYS 文档补充后端能力表和调用约定。

- 13:57（UTC+8）PROP 第三参数区分旧 fd、新 fd 和路径属性查询，旧结果长度保留。VFS 在同一次持锁期间取得大小、mode、UID/GID 和可选修改时间；stat 经 Fileman 直接查路径，fstat 保留 inode 后查询，用户拷贝失败返回 EFAULT。共享 Unisym stat 头补充属主和属组，中文 FILESYS 文档补充权限表、字段及兼容说明。

- 13:09（UTC+8）普通文件 mmap 按 fd 打开方式和挂载限制保存权限上限，mprotect 在执行 pin 前检查整个区间。VMA 逻辑权限随拆分、合并、fork 和缺页重检查保留，ELF 与 RELRO 同步维护。新增持久 no_execute 挂载策略，覆盖启动和文件执行映射；noMMU 明确拒绝文件及结构体映射请求。MEMOMAN 中文文档补充权限表与平台限制。

- 11:34（UTC+8）ELF 主程序和 PT_INTERP 解释器统一经 OpenExecutable 按请求进程凭据检查目录搜索与文件执行权限，持有同一 inode 加载并返回建栈信息。EXEC/EXET 按消息发送线程核对调用进程。noMMU 静态 PIE 共用授权入口，逐次读取时持有 VFS 锁，拒绝 PT_INTERP 并回收加载失败的映像内存。内置 /md0 程序卷普通文件合成权限设为 0755。

## 2026-11-17

- 18:47（UTC+8）屏幕信息通过 Ring1 发布显示代理保存的设备句柄关联显示驱动名；保留内核显示驱动原有的 `driver_data` 查找路径，修复 Bochs 已接管但显示 `(unregistered)`。

- 17:55（UTC+8）VFS 为 inode 增加 UID/GID 和权限位，按挂载策略合成元数据。用户文件操作按调用进程凭据逐段检查目录搜索权限，打开和截断检查目标文件，创建、删除和改名检查父目录。目录 fd 和读写方向纳入校验，卸载后的工作目录由 inode 标识判定是否仍有效。

- 15:15（UTC+8）用户态 kill 按调用进程和目标进程的 UID 授权，限制跨进程向内核服务和驱动发信号，信号 0 也检查权限。内核内部信号沿用原入口。H743 对尚未实现的信号投递返回 ENOSYS。

- 11:27（UTC+8）公共消息发送路径使用 TaskCount 位服务 PID 位图，按解析出的目标进程控制用户态 COMM。保留图形、设备管理、x86 网络服务和 init 的入口，内核内部消息沿用原路径。

- 10:53（UTC+8）为进程增加单 root 凭据，默认 UID/GID 为 0。fork 和 spawn 继承凭据，execve 保留当前进程凭据。x86/x64、RISC-V 和 H743 通过 GETI 查询核心、进程、线程及用户身份，通过 SETI 设置 UID/GID，首轮仅接受设为 0。

## 2026-11-16

- 22:32（UTC+8）flap32 和 uefi64 在确认 PCI 消息中断静默、I/O APIC 路由已屏蔽后，为相关 DRHD 准备并提交 EIME。部分提交或启动路由解屏蔽失败时先恢复屏蔽，再逆序停用重映射。可安全回退时按 BSP 实际 LAPIC 模式重建兼容路由，硬件状态不明则停止初始化。

- 22:12（UTC+8）x86/x64 内核通过公共 IOMMU 接口分派 DMA、中断重映射和故障事件。NVMe 与 xHCI 通过 Devsman 绑定和释放 MSI/MSI-X，AHCI 的兼容 INTx 判断交给 Devsman。启动识别 DMAR 和 IVRS，当前启用 Intel 硬件后端。

- 21:55（UTC+8）Intel VT-d 实现迁入 devdriv/core/iommu，命名空间统一为 VTd。flap32、uefi64 和 long64 的内核源列表用通配符纳入该层目录。 公共 IOVA 映射和解绑入口保留在 memoman-iova.cpp，VT-d 硬件操作由 Intel 后端负责。

- 21:43（UTC+8）flap32 和 uefi64 按 PCI 设备及 I/O APIC 的 DRHD 归属启用多单元中断重映射。各单元独立分配、失效并回收 IRTE，多单元采用 xAPIC 格式。启动失败时屏蔽受影响的路由，逆序停用单元。VT-d 接口归入 Vtd 命名空间，DMA 映射继续使用 Iova。

- 19:38（UTC+8）flap32 和 uefi64 按设备归属为各 DRHD 准备直通 Context Table，再逐单元启用 DMA 翻译。运行时 DMA 失效和故障检查沿用域所属单元。启用失败时逆序回退，硬件状态无法确认时停止设备驱动启动。

- 18:44（UTC+8）Rust i686 用户程序同步 LLVM data layout 并链接 Mecocoa `crt0.o`，由 `_start` 完成运行库初始化、调用 Rust `main` 并经 `exit` 退出；构建依赖跟踪启动对象和 `libx86.a`，修复新版 `core` 的 x87 ABI 检查及产物入口为零的问题。

- 17:59（UTC+8）Mecocoa i686 Rust 目标登记为 Unix family，迁移到 2026-11-16 nightly 和 edition 2024，按新版 schema 固定静态重定位；`mcca-rt` 移至 `accmlib/rust`，用户运行库接入 Mempool 带对齐分配并注册 Rust `GlobalAlloc`，示例启用官方 `alloc` 验证 Box、Vec、String 及 64 字节对齐对象。

- 15:42（UTC+8）flap32 和 uefi64 在 PCI 枚举后解析各 DRHD 的设备 Scope，按 Segment 匹配 PCI 端点、桥下游和 include-all 归属，并记录 I/O APIC 的所属单元和 Source ID。该阶段保留单 DRHD 接管路径。

- 15:33（UTC+8）flap32 和 uefi64 按 DMAR 中的 DRHD 数量分配 VT-d 状态。寄存器、DMA 上下文、失效队列、中断重映射表和故障记录归各自单元，DMA 域沿用所属单元执行失效和回退。接管条件仍为单个 include-all DRHD。

- 14:01（UTC+8）flap32 和 uefi64 的 Ring1 驱动可以运行时逐项绑定和释放 MSI-X 表项。事件和 ACK 按表项及绑定代次处理，关闭设备时释放对应绑定。 e1000 驱动在 Intel 82574L（8086:10D3）上将 RX 与链路事件绑定到表项 0、TX 完成事件绑定到表项 1。第二项绑定失败时先释放第一项，再回退到原有中断路径。

- 12:12（UTC+8）flap32 和 uefi64 为单 DRHD 下匹配 DMAR Scope 的设备恒等映射固件保留区，普通 DMA 分配和解绑避开 RMRR。

- 11:14（UTC+8）flap32 和 uefi64 在 APIC 模式确定后为当前接管的单 DRHD 启用 VT-d Fault Event。中断有界收集并清除故障记录，由设备服务线程限流输出；保留 QI 错误位及不支持故障中断时的同步检查。

## 2026-11-15

- 19:47（UTC+8）flap32 和 uefi64 共用 BSS 中的 IRQ 向量状态表。Ring1 与内核消息中断从各自的额度申请向量，关闭中断源并清空目标 LAPIC 上的在途中断后回收。共享 GSI 在最后一个绑定释放时回收，非 PCI Ring1 在 PIC 下使用固定向量，在 I/O APIC 下按 GSI 申请动态向量。

- 18:47（UTC+8）flap32 和 uefi64 在启动时共用普通设备 IRQ 入口生成器。Ring1 和内核消息中断按向量使用启动时生成的入口，进程页表保留入口页的只读内核映射。生成成功后 flap32 的 Ring1 向量池可用 32 项，静态汇编入口可回退。

- 15:59（UTC+8）flap32 和 uefi64 共用 Devsman 固定中断绑定与释放，PS/2 键鼠和串口使用同一接口。内核按目标架构安装 IDT 门，固定路由在驱动绑定前保持屏蔽。

- 15:40（UTC+8）flap32 的 PIT、RTC 和 PS/2 初始化沿用 Unisym 的现有入口。Devsman 先安装并启用固定中断路由，再在本核中断关闭的情况下初始化设备，APIC 模式随后恢复 8259 的屏蔽状态。

- 14:48（UTC+8）flap32 的兼容 I/O APIC 模式按 MADT 选择控制器和 GSI，并应用 ISA IRQ Override。PIT 使用 MADT 指定的单条边沿路由，拓扑不可用时沿用固定 24 路及 PIT 双引脚兼容配置。Ring1 ISA 与内核 GSI 绑定共用解析结果，固定 ISA 驱动在就绪后开启电平路由。AHCI 使用 PCI INTx 资源绑定 GSI，绑定失败时轮询。

- 13:13（UTC+8）x86／x64 在启动时按 PCI、xHCI、I/O APIC 和 Ring1 中断预算选择 VT-d IRTE 容量，按二次幂分配 256 至 32768 项。硬件表由 `UniquePtr` 管理，空闲项复用 `Bitmap`，运行期间表地址保持固定，缓存失效确认后才回收表项。

- 12:28（UTC+8）补全 ACCM 正常退出生命周期：实现 `atexit`、`__cxa_atexit` 和 `__cxa_finalize` 的不限量逆序回调登记，x86 CRT 在 `main` 返回后经 `exit` 执行已登记析构，再由 `_exit` 终止进程；移除签名错误的空 `atexit` 实现。

- 11:45（UTC+8）flap32 和 uefi64 共用 BSP 的 x2APIC/EIME 启动决策，先安装并提交带屏蔽的 VT-d 路由，再切换 LAPIC。准备失败时恢复兼容路由。flap32 AP 上线前确认本核已采用 BSP 模式，xHCI、NVMe、Ring1 和 ACPI GSI 共用重映射路径。旧 I/O APIC 支持在屏蔽下切换触发模式完成 EOI，flap32 AHCI 在 EIME 下使用轮询。

## 2026-11-14

- 22:14（UTC+8）恢复 Unisym 共用头文件中 ACCM 的 `errno` 声明，并使 libc 的 `_errno()` 使用相同的 C 链接约定，修复 x86 ACCM 文件和套接字封装的编译错误。

- 21:56（UTC+8）x64 使用 DMAR I/O APIC Scope 为启动 ISA、ACPI GSI 和 Ring1 INTx 建立 IRTE，按物理 pin 完成重映射电平中断。固件已启用 x2APIC 且 VT-d 与 I/O APIC 均满足条件时，在启动驱动前提交 EIME。xHCI、NVMe 和 Ring1 使用重映射 MSI/MSI-X，兼容模式继续支持原有消息格式。

- 21:15（UTC+8）统一 flap32 与 x64 的 I/O APIC 路由管理，登记启动 ISA 路由并集中维护 ACPI GSI 与 Ring1 路由的归属、共享引用和屏蔽状态。ACPI 解绑等待回调退出后恢复原 RTE，Ring1 电平中断继续等候各绑定 ACK，flap32 的 PIC 模式继续使用原有屏蔽路径。

- 20:09（UTC+8）将 I/O APIC 路由锁及 GSI 绑定冲突检查扩展到 32 位 x86，统一 `x86_ioapic_` 路由接口。x86 保留固定基址和 24 路 GSI，x64 继续按 MADT 查找控制器。

- 19:57（UTC+8）x64 I/O APIC 启动配置、ACPI GSI 与 Ring1 共用路由锁，保护 selector/data 窗口及路由更新；同一 GSI 拒绝跨路径重复绑定，屏蔽操作只修改 RTE 低 32 位的 mask 位。

- 15:52（UTC+8）LSI SAS 对已枚举的 SATA 硬盘在分区挂载流程后尝试只读 SAT IDENTIFY DEVICE，报告型号和设备声明的 SMART、LBA48、TRIM 能力；不改变常规读写，不发送 SMART 或 TRIM 命令。

- 15:36（UTC+8）x64 LSI SAS／Parallel 硬盘在 READ CAPACITY(10) 饱和时读取 64 位容量，跨 32 位 LBA 的读写使用 16 字节命令；修正 GPT 高 LBA 分区及备份表读取的位宽限制。保留 BusLogic 和光驱原有命令路径。

## 2026-11-13

- 16:36（UTC+8）H7 设备树登记两路 SDMMC、SD 卡及已识别的分区，SDMMC1 引脚由板级配置提供。首个可用 FAT 卷继续挂载到 /mnt/sd0.0。

- 15:00（UTC+8）H7 登记 FMC 控制器、RCC 状态和 SDRAM 子节点，集中配置 SDRAM 地址、容量及保留区；早期初始化失败时不将 SDRAM 加入内存池。

## 2026-11-12

- 11:32（UTC+8）H743 新增独立 GCC 构建入口、GNU 链接脚本及 GAS 启动与上下文汇编，复用当前 Keil 源码清单和向量顺序，初始化数据、全局构造和驱动登记表，产物使用独立目录。

## 2026-11-11

- 18:09（UTC+8）H7 XART 按 Unisym 实例登记 UART/USART 和板级引脚描述；设备节点增加四态 rcc_state，由 GPIO、XART 驱动登记 RCC 状态，摘要统一显示并仅在 Disabled 时省略详情，移除调试层的 UART 专用查询。

## 2026-11-10

- 21:39（UTC+8）Devsman 声明按十个领域分组，USB、网络及调试组内按用途排列；保留原有签名、默认参数和条件编译范围。

- 19:44（UTC+8）公共按名节点查询及递归查找开放给 H7，修复 GPIO 登记调用 FindNamedNode 的链接错误。

- 19:35（UTC+8）GPIO 共用控制器登记和状态查询，H7 自动登记全部端口，设备树按实时 RCC 状态展开引脚；Intel 接入公共状态查询，板级 LED、按键配置集中到 unicfg，配置头直接包含 GPIO 类型定义。

- 14:02（UTC+8）H7 登记 USB 供电和触摸的软件 I²C 总线、器件及板级资源，关联现有驱动对象；触摸初始化失败和关闭时先注销器件、总线，再释放 runtime。

- 13:51（UTC+8）设备树 H 输出新增 MMIO、具名 GPIO、总线地址和配置参数显示，并显示节点的控制器关联；USART1 引脚登记使用板级端口字母，GPIO 复用查询正确提取 AF 编号。

## 2026-11-09

- 21:46（UTC+8）H7 MSC 接通公共探测、分区登记与 VFS 挂载；拔出和角色切换先确认传输停止，再取消请求并解除驱动引用，卸载等待旧文件引用释放。USB 存储补齐整盘 FAT12/16/32 挂载；板级 MscWriteEnabled 默认关闭写入，保留验证后开放入口。

- 20:45（UTC+8）鼠标消息链统一使用 MouseGeneralMessage，PS/2 按包头符号位恢复完整位移，USB 保留八位有符号解码；移除 HID 位移拆分，队列合并及光标、窗口移动检查宽整数边界，同步 H7 鼠标例程。

- 20:39（UTC+8）H7 MSC 按端点包长限制单次最多 8 KiB，读写改用设备持有的堆缓冲；USB 服务推进超时取消，确认通道停止并清理 FIFO 后结束命令，停止失败保留缓冲。OTG Bulk 检查长度及底层提交结果。

- 15:38（UTC+8）H7 OTG2 内置 FS PHY 初始化保留 USB 睡眠时钟、关闭 ULPI 睡眠时钟，适配 RTOS 空闲任务的 WFI。

- 15:15（UTC+8）修复 x86/x64 切换分辨率后光标仍受启动尺寸限制的问题，光标绝对与相对移动改用当前屏幕窗口尺寸裁剪。

- 14:09（UTC+8）H7 USB OTG Host 接入现有 OTGHostDevice 枚举器：端口稳定等待、复位和恢复分阶段推进，URB 完成经持久通道记录交给 USB 服务线程，支持枚举超时有限重试及拔出清理。Unisym 增加实际毫秒推进接口并保留无参路径，Hub 等待适配实际时间；H7 接入 USB 宿主分配器，时序和重试参数放入板级 unicfg。

## 2026-11-08

- 20:58（UTC+8）`void RgbLcd_PumpPresentation();` H7 硬件光标移动改为 VBlank 一致提交，分离逻辑位置、待生效与已显示窗口，合并连续移动；通过重载完成中断和 Graphic 服务循环推进最后请求，保留初始化与迁层脱离的即时提交。


- 12:41（UTC+8）实现 H7 多图层 Stage D 的层链、层面绘图与光标迁层。
	- 屏幕持有 Dchain，各硬件层绑定独立 LayerManager2；层面按实际 pitch 和 RGB565/ARGB8888 格式读写、裁剪。
	- Cursor 迁入第二层，以层内坐标绘图、屏幕坐标定位；移动只更新覆盖窗口，替换静态红块。
	- 同步修正点击、悬停、置顶和窗体遍历对首项光标的依赖，保留软件光标及迁层失败回退。

- 10:35（UTC+8）将 Graphic 的触摸设备登记、帧消费、主指光标转换与鼠标按键合并移入 `graphic-touch.cpp`，保留原有输入行为。

- 完成触摸接口与 H7 GUI 接入重构。
	- Unisym 使用 Point/Rectangle 描述触点和范围，查询接口统一使用 get/is 命名，按设备容量分配 UniquePtr 存储；Touch.cpp 实现帧槽交接、硬件 ID 跟踪、主指事件、取消与解绑。
	- GT 驱动直接写采集槽，应答重试保留原槽；原始接收区和兼容快照移入持久存储。
	- Graphic 借用只读帧处理点击和拖动，主指抬起后等待全部离屏；移除大帧结构、复制队列和重复跟踪。

## 2026-11-07

- 17:48（UTC+8）实现 H7 多图层 Stage A。
	- 屏驱增加私有 ARGB8888 面描述、带源行距/长度检查的裁剪提交；使用 0xC00BC000 的 2 KiB 前缓冲，容量 16×32、pitch=64，另外 2 KiB 保留。
	- 初始化时提交 alpha=127 的半透明红色测试面，以 15×24 窗口显示在 (200,150)。
	- 启用覆盖层前检查像素读回及相邻 guard，失败保留单主层；增加初始化寄存器输出。

- 15:56（UTC+8）修复 STM32H7 开启 `CONFIG_DEBUG_STACKSIZE=1` 后的启动 UsageFault。
	- 切换到 PSP 时显式清除 `CONTROL.FPCA`，使实际异常栈帧与 H7 汇编使用的八字基本帧一致，修复栈错位导致的零返回地址。
	- 移除临时切换采样、转储函数和约 6 KiB 环形缓冲区；汇编文字池前显式对齐。

## 2026-11-06

- 修复 x86/x64 存储等待与唤醒：复用定时 IRQ 的 Callback 路径，使 FileSys、Devsman 可以等待完成通知，不再依赖 Devsman 派发自身的唤醒。
- 用栈上链表节点登记同控制器的多个等待者；在调度锁内登记、阻塞和通知，以等待编号隔离迟到定时器，并在线程销毁前移除节点。
- 存储等待开销优化
	- 公共等待保留初始短轮询；运行期有 IRQ 时按原始剩余期限安排唤醒，无 IRQ 时每 tick 阻塞后检查，初始化及 IF 关闭时仍有限轮询。
	- AHCI 仅在启用中断完成时获取完成锁；保留两条路径的错误检测、状态清理和原有事务 Mutex。
	- SCSI 删除无 IRQ 时重复的 10ms 延迟轮询，保留最早请求期限服务和无请求时取消定时器。
- 存储恢复结果统一
	- Unisym 增加统一恢复结果，分别表示原提交路径可用、受影响请求 DMA 已停止、对应引擎及共享 DMA 区已停止；不混同命令成败。
	- BusLogic、LSI MPI 提供详细恢复结果并保留原 bool Recover()；复位、请求失败处理、重新初始化及 SAS 目标身份验证顺序保持不变。
	- AHCI 按引擎停止结果处理共享区；NVMe 将请求停止依据传到数据缓冲收尾；PATA 保留 ATA 忙状态对 PIO 回退的限制；SCSI 不重复处理请求生命周期。
