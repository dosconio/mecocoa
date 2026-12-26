# 串口定位、状态查询与分布式接管

## 使用入口

串口由内核中的 SerialObject 管理。chserial 通过 COMM 向 Task_Distrib 发送请求，由服务定位串口并返回状态快照。

| 命令 | 含义 |
| --- | --- |
| chserial distributed | 申请接管命令所在的串口，确认后等待结束通知 |
| chserial distributed --device PATH | 从当前终端申请接管 PATH 指定的物理串口 |
| chserial release --device PATH | 由 root 从控制终端归还 PATH 指定的串口 |
| chserial status | 查询命令进程当前终端关联的物理串口 |
| chserial status --device PATH | 查询 PATH 指定的 /.dev 设备树节点 |

显式目标使用设备树中的实际节点路径。x86/x64 内建串口集中放在 /.dev/uart-root 下，例如 /.dev/uart-root/uart@com2。控制器原来的 /.dev/pci-root/…/isa@…/uart@com2 路径也能选择同一个串口。节点的 node-name、driver-name 等属性文件不能作为目标。下位机的 uart@com2 等节点名称和上位机 Windows 的 COM 编号分别描述各自的设备。

当前查询与接管通过设备层的串口关联支持 x86/x64 内建端口和 STM32H7 的 XART1。H7 的入口为 /.dev/uart-root/usart1，节点直接保存 XART1 对应的 SerialObject 运行关联，并由其 VTTY 保存反向节点指针。其他 H7 UART/USART 登记硬件资源；创建对应 SerialObject 和 VTTY 并建立关联后，才能通过 chserial 选择。

## 对象关系

~~~text
显式串口路径 → VFS → DeviceTreeHandle → UartBus → controller → runtime.serial_port → SerialObject
显式控制器路径 → VFS → DeviceTreeHandle → 控制器节点 → runtime.serial_port → SerialObject
H7 显式串口路径 → VFS → DeviceTreeHandle → UartBus.runtime.serial_port → SerialObject
当前终端 → ProcessBlock.focus_tty → vtty_type_t.device_node → UartBus
~~~

x86/x64 的硬件控制器由 RegisterPlatformDevice 登记，保存驱动绑定、I/O 地址和 IRQ。RegisterSerialPort 在 uart-root 下建立同名 UartBus，使用已有的 controller 字段关联原控制器，再将明确类型的 runtime.serial_port 借用指针发布到控制器上，并将 runtime_kind 标为 Serial。驱动自行解释 binding.driver_data，Task_Distrib 通过 Devsman::GetSerialPort 取得运行对象。

例如 uart-root/uart@com2 表示 COM2 的串口入口，原 ISA 子树中的 uart@com2 表示其硬件控制器。两种路径解析到同一个 SerialObject，查询、接管和归还共享同一份模式与占用状态。UartBus 节点通过内部指针关联控制器，设备树目录直接提供串口入口。

H7 的 usart1 节点同时描述 UART 硬件和串口入口，binding.driver_data 保存 UART_t 对象，runtime.serial_port 保存 SerialMainUART() 返回的 SerialObject。GetSerialPort 优先读取目标节点自身的 Serial 运行关联，再按 UART 入口的 controller 字段查找。XART1 资源登记完成且 VTTY 有效后发布双向关联。重复登记会检查并补齐关联，已有节点运行对象或 VTTY 反向节点发生冲突时拒绝覆盖。

串口登记在启动阶段完成，先准备控制器资源，再建立入口并发布运行对象。重复登记同一个端口返回已有节点，绑定另一个运行对象或不同控制器时拒绝覆盖。资源和节点准备失败会报告日志，已准备的控制器可以在后续登记时重试。

vtty_type_t.device_node 指向终端背后的 uart-root 串口入口。图形终端默认保存 nullptr。它是借用关联，不持有设备节点的所有权。内建 UART 在启动期完成登记，其节点和 SerialObject 的生命周期覆盖串口 VTTY。UnregisterDevice 会拒绝移除仍关联串口运行对象的控制器和入口；动态串口需要在停止 I/O 并解除运行对象、VTTY 关联后才能移除节点。

当前启动顺序先建立串口 VTTY，再由串口设备登记写入反向关联，之后启动服务。新增平台若采用不同初始化顺序，需要在两者都建立后补齐关联。

## 默认终端查询

服务使用 IPC 提供的源 TID，通过 ProcessBlock::AcquireActive 取得请求进程引用。读取 focus_tty 时持有该字段的互斥锁，再按现有顺序取得 console_waiters_mutex，确认终端仍在 vttys 中后读取 device_node。离开保护范围后，只继续使用静态 UART 节点。

这种反向定位避免查询线程递归遍历整棵设备树。设备树同时包含 USB 等会被其他服务移除的节点，直接沿 subf、next 裸遍历可能与节点释放竞争。默认查询只使用当前终端已登记的关联，不进行周期扫描。

图形终端或没有串口关联的终端返回 -ENOTTY。命令进程继承 cot 的 focus_tty，因此从串口 cot 执行 status，可以定位到接收该命令的串口。

## 显式路径查询

DistribSerialQuery 包含请求进程中的路径地址和字节长度，长度不包括结尾的 NUL。两者都为零时查询当前终端。

服务按以下顺序处理显式路径。

1. 检查地址、地址范围和长度。允许的路径长度为 1 到 255 字节。
2. 将路径完整复制到内核堆缓冲，补 NUL，并拒绝内嵌 NUL。
3. 检查 /.dev/ 前缀，使用请求进程凭据执行 Filesys::Open。
4. Filesys::GetDeviceTreeNode 检查文件系统、目录类型和 DeviceTreeHandle 的零 marker，取得节点。
5. Devsman::GetSerialPort 从串口入口的控制器关联或所选控制器的 runtime.serial_port 取得运行对象，读取串口状态，关闭文件。
6. 释放请求进程引用，再向原发送线程异步发送 QuerySerialAck。

Filesys::GetDeviceTreeNode 返回借用节点，不提供设备节点存活引用。当前串口查询依赖内建 UART 的静态生命周期。动态设备接入时，必须补充节点引用或拓扑同步，并在移除设备前清除所有 VTTY 反向关联。打开 VFS 文件和持有 vfs_lock 本身不能代替设备管理层的移除同步。

## 状态快照

DistribSerialInfo 使用本机 IPC ABI。申请者 TID 使用 stduint，状态、模式和统计使用 32 位字段。

| 字段 | 含义 |
| --- | --- |
| status | 零表示成功，负值表示 errno 错误 |
| name | 设备节点短名称，容量由 DistribSerialNameCapacity 定义，包含结尾 NUL，使用有界复制 |
| mode | 当前 SerialType，命令按枚举名称显示 |
| available | SerialObject 的硬件可用性标记 |
| has_vtty | 是否找到仍存活的关联 VTTY |
| vtty_id | has_vtty 为真时有效，取 vtty_type_t::id |
| requester_tid | Distributed 模式下申请接管的线程 ID |
| received_bytes | Task_Distrib 已从本次接管的原始接收队列取出的字节数 |
| dropped_rx | 接收队列已满时丢弃的字节数 |
| dropped_output | 原 VTTY 输出缓冲满后丢弃的普通输出字节数 |

读取 VTTY 元数据时持有 console_waiters_mutex，回复中不暴露内核指针。VTTY ID 由位图分配，不能使用 vttys 链表下标代替。

available 表示下位机对 UART 的可用性判断，不表示上位机连接状态。当前 x86/x64 只给通过 SCR 探测的串口登记节点，未登记端口的显式路径会返回 -ENOENT。占用者由接管请求确定，上位机握手属于后续连接阶段。三个字节计数按 uint32 回绕。

## IPC 和资源约束

Probe/ProbeAck 和 QuerySerial/QuerySerialAck 分别配对。服务收到请求后继续通过 sysrecv 阻塞等待消息，异步回复允许命令尚未进入接收时先把回复排队。

chserial 发送请求后等待指定服务，检查 syscall 返回值、回复源 TID 和消息类型，再检查状态码。当前 COMM 不回填实际复制长度，接收缓冲每次初始化，查询参数仍需独立校验。

请求的地址字段使用当前进程架构的 stduint。命令和内核采用同一架构 ABI。它们是本机 IPC 数据，不是上位机线缆协议。

路径缓冲使用堆分配，避免把较长路径放在内核服务栈。读取用户路径、打开文件、访问终端元数据和回复 IPC 分别在各自的保护范围内完成。发送回复时不持有终端或文件系统互斥锁。

## 受控接管

各平台共用 SerialObject 的接收入口。CONFIG_ENABLE_DISTRIBUTED 控制接管字段和同步操作。8250 的寄存器发送留在 x86/x64 驱动分支，STM32 的中断继续将 RDR 数据按批交给 Receive。

Task_Distrib 串行处理 AcquireSerial，按与 status 相同的规则选择目标。硬件必须可用，配置模式允许 Debug 和 Terminal。已被接管的串口返回 -EBUSY 和占用者 TID。若关联 VTTY，其普通输出缓冲必须可用。一个串口可以同时承担日志、默认终端和接管目标三种角色。

1. Task_Distrib 在受理请求前从堆上分配 SerialChannel。每个通道的原始接收容量由服务内的 SerialRxCapacity 指定，当前为 1024 字节。接管成功后由服务持有通道，串口借用它来交付每批输入。服务同时检查中断事件队列，预留结束通知，并为活动通道登记一次所有者检查。准备失败通过 AcquireSerialAck 报错，原路由继续工作。
2. 服务异步发送 AcquireSerialAck。成功表示受理。chserial 随即等待 SerialEnded。在串口 cot 中前台执行时，cot 通过已有的子进程等待机制暂停，旧进程保留各自的 focus_tty。从图形终端显式接管时，由运行这条前台命令的 shell 等待其退出。
3. 接管与 Fileman 延迟启动 cot 使用同一把控制互斥锁。串口的原子计数覆盖原模式接收、终端输出和发往该 UART 的日志。服务只在普通 I/O 计数为零时发布接管。等待空闲的时限为一秒，超时则释放已准备的缓冲，向 chserial 发送带错误码的 SerialEnded。
4. 切换时仅将指向该串口 VTTY 的 default_vtty 清空。con0_out 继续描述实际日志出口。输出时识别 UART 后端和它的 SerialObject，只抑制发往被接管端口的日志。屏幕和其他串口仍按各自的配置输出。
5. 切换后的字节直接进入原始接收队列。回车、退格和 Ctrl+C 均按原字节传递。串口中断在队列首次需要处理时发送 Interrupt 事件，Task_Distrib 按 SerialRxBatchSize 分批读取，当前每批最多 64 字节，有积压时继续通知。取出的字节按下述 AW1 文本协议解析。
6. 原 VTTY 的待输入数据留在原队列。其新输出在已有输出缓冲中依次预留空间，写满后丢弃超出部分并计数。期间没有缓冲读取者，output_used 表示已预留长度。协议发送使用 Task_Distrib 专用的 WriteDistributed，等待发送寄存器超时可返回已发送的长度。

## 归还与失败恢复

在另一个终端以 root 执行 `chserial release --device PATH`。Task_Distrib 检查发送进程的有效 UID，通过设备树定位串口。路径有效但端口未被接管时返回 -ENOTCONN。释放和接管由同一服务线程串行处理。

1. 服务关闭新 I/O 的入口，等待已进入的接收、缓冲写入和通知完成。归还窗口内收到的字节丢弃，普通输出返回零，指向该串口的日志继续抑制。尚在分布式接收队列中的字节随通道释放。普通终端只处理路由重新开放后交付给它的字节。上位机应在归还前停止发送协议数据。
2. 服务将已缓存的原 VTTY 输出按写入时预留的位置顺序补发到 UART。8250 补发整批共用一秒时限。硬件来不及发送的字节计入本次归还结果。只有本次接管实际清空了默认 VTTY 且当前默认值仍为空，才恢复原默认指针。
3. 普通路由重新开放，端口恢复原来的 Terminal 或 Debug 模式。原申请者收到 SerialEnded 后退出，cot 的子进程等待随之结束。释放命令收到 ReleaseSerialAck 后显示结果。这两条消息的 int32 结果为零时表示成功，正值表示端口已归还且有相应字节数未能补发，负值表示错误。保存待重试的结束答复只需保留 TID、类型和结果，通道缓冲可以立即回收。
4. 有活动通道或待发结束答复时，服务共用一个约一秒的一次性定时消息。收到 Devsman 发来的本轮消息后，检查申请者是否仍存活并重试待发答复。申请者退出走同一归还路径。若定时消息未投递，下一条普通请求或接收事件可触发逾期检查；在完全静默且定时消息丢失时，自动恢复可能延后。
5. 接管时等待普通 I/O 空闲的时限为一秒。接管后的 HELLO 和 READY 各有独立等待时限，超时清理后归还。分布式就绪后，BYE、外部释放或申请者退出触发清理。关闭上位机串口连接本身不会结束仍存活的下位机 chserial，自动断线判断由后续上位机接入阶段处理。

## AW1 文本协议

Stage 1 使用串口工具手动模拟上位机。串口处于 Terminal 时先发送 chserial distributed；接管完成后等待 AW1 WAIT，再输入协议报文。

### 报文语法

~~~text
AW1 <操作码> <目标> ["内容"] LF
~~~

字段使用单个空格分隔。操作码区分大小写，目标使用本机 stduint 范围内的无符号十进制整数。控制消息目标为 0，cot 消息目标为 cot 主线程 TID，日志消息目标为日志 VTTY ID。无内容的操作接受省略内容字段或显式空字符串。有内容时必须加双引号，即使内容为空。每条连接同时等待一个控制请求的答复，终端与日志消息可主动推送。

内容字节采用 UTF-8，也允许用 \xHH 表示任意字节。接收端接受 LF 或 CRLF 行末，发送端统一使用 LF。内容中的换行必须转义。支持的转义为 \n、\r、\t、\\、\" 和 \xHH。发送工具需将这些转义作为字面文本发送，再追加真正的行末。

DistribFrameCapacity 当前为 512 字节，包含行末 LF；CRLF 的 CR 也占容量。解码后内容上限由 DistribPayloadCapacity 指定，当前为 96 字节。长输出拆分发送，UTF-8 字符可以跨数据报文，上位机应使用连续的解码器。长度超限或语法错误返回 ERR，超长报文丢弃到 LF 后恢复。原始接收队列溢出时清空未处理字节，重置解析状态，并丢弃到后续 LF 后恢复；rx dropped 反映这些丢弃字节。

### 握手

每次等待 HELLO 或 READY 的时限由 HandshakeTimeoutSeconds 指定，当前为 60 秒，便于手动输入。收到有效 HELLO 后重新计算等待 READY 的时限。就绪后由人工发送 PING，本阶段关闭主机端串口连接本身不会自动结束已经就绪的下位机通道。

~~~text
Mecocoa -> AW1 WAIT 0
Host    -> AW1 HELLO 0 "PHINA.NET"
Mecocoa -> AW1 WELCOME 0 "PHINA.NET"
Host    -> AW1 READY 0
Mecocoa -> AW1 READY_ACK 0 "STM32H743IIT6"
Host    -> AW1 PING 0
Mecocoa -> AW1 PONG 0
~~~

HELLO 内容为固定握手标识 PHINA.NET，按长度及大小写精确校验，WELCOME 原样回送。等待 READY 时允许重发 HELLO，就绪后允许重发 READY 并再次确认。握手期间可以发送 BYE，其他业务命令返回 NOT_READY。就绪后重新握手需先结束并重新接管通道。

READY_ACK 可以携带 UTF-8 主机名。该名称与默认进程环境中的 HOST 使用同一来源，内容仅包含名称本身。名称为空或超出内容上限时，发送不带内容的 READY_ACK。上位机接收无内容或无效名称时仍完成握手，设备名使用连接端点。

### 系统资源状态

~~~text
AW1 SYS_GET 0
AW1 SYS_STATUS 0 "1 <total> <used> <free> <cpu_permille> <temp_mC>"
~~~


SYS_STATUS 保持版本 1 的六字段格式。CPU 百分比和温度尚未提供时为 `-`；CPU 累计计数通过独立查询返回，由上位机计算整体和各核占用率。

#### CPU 累计计数

握手完成后，上位机请求一轮各逻辑核心的累计计数：

~~~text
Host    -> AW1 CPU_GET 17
Mecocoa -> AW1 CPU_CORE 17 "1 0 12000 88000"
Mecocoa -> AW1 CPU_CORE 17 "1 1 25000 75000"
Mecocoa -> AW1 CPU_END 17 "1 2 2"
~~~

| 报文 | 内容字段 |
| --- | --- |
| CPU_GET | 不携带内容；目标字段为上位机生成的查询编号，范围 0～4294967295 |
| CPU_CORE | `1 <core_id> <busy_ticks> <idle_ticks>`，分别为内容版本、核心编号、累计忙碌 tick、累计空闲 tick |
| CPU_END | `1 <core_count> <reported_count>`，分别为内容版本、核心编号范围大小、成功返回的 CPU_CORE 条数 |

同一轮响应原样回送查询编号。累计计数使用十进制无符号 64 位整数，不随查询清零，也不受设备指针宽度影响。核心编号范围为 `0..core_count-1`；尚未初始化或不可采样的核心不发送 CPU_CORE，不能视为占用率 0%。没有可用核心时仍返回 CPU_END，其 reported_count 为 0。

一条连接同时只允许一轮 CPU 查询。前一轮尚未完成、未启用 CONFIG_DEBUG_CPUSUSAGE、请求携带内容或查询编号超出范围时返回 ERR / BAD_OPERATION；握手未完成时返回 NOT_READY。拒绝重复请求不会覆盖正在进行的查询。旧固件也可能以 BAD_OPERATION 拒绝 CPU_GET，上位机应保持联结和其他监控功能。

Task_Distrib 复用 FlushOutput 通知分批推进，每轮最多发送一条有效核心数据，全部检查完后发送 CPU_END。计数读取结束并释放调度锁后才进行格式化和发送。各核依次采样，属于近似同期数据；CORE、END 之间可以穿插 PONG、终端和日志报文。断开、释放或发送失败会取消剩余上报，不保证返回 CPU_END。

上位机收到 CPU_END 后校验查询编号、版本、核心编号范围、重复核心及接收条数，校验通过后提交整轮采样；超时或数据不完整则丢弃本轮并记录监控警告，不应仅因此主动断开联结。迟到响应不得混入其他查询。

占用率由相邻两轮的累计计数差计算：

~~~text
单核占用率 = Δbusy / (Δbusy + Δidle)
整体占用率 = ΣΔbusy / Σ(Δbusy + Δidle)
~~~

首次采样只建立基线。计数倒退、设备重新连接，或某核心在上一轮缺失时，重新建立该核心基线；时间差为零时不计算百分比。汇总只包含两轮均有有效样本的核心，有缺失时应注明部分核心可用。四核中一个核心满载、其余空闲时，整体占用率约为 25%。趋势历史保存在上位机，每次刷新只请求一轮数据，详情窗口复用同一批采样。

手动验证：握手后发送 CPU_GET，检查各核编号及结束条数；间隔一段时间再次请求并计算差值。多核设备还应在上报期间发送 PING，以及发送 BYE 验证取消流程；对携带内容、重复查询和关闭统计配置的情况验证 BAD_OPERATION。

### 远程 cot

COT_OPEN 为本连接创建专用 VTTY 和 cot，COT_OPENED 返回主线程 TID。MaxRemoteCots 当前限制每条连接最多四个 cot。创建沿用现有 cot 加载、标准描述符和 bindings 机制。每个 VTTY 沿用现有的 4096 字节输入及 4096 字节输出分配。

~~~text
Host    -> AW1 COT_OPEN 0
Mecocoa -> AW1 COT_OPENED 42
Mecocoa -> AW1 COT_DATA 42 "root@localhost / $ "
Host    -> AW1 COT_WRITE 42 "ls\n"
Mecocoa -> AW1 COT_WRITTEN 42 "3"
Mecocoa -> AW1 COT_DATA 42 "bin boot dev ..."
Host    -> AW1 COT_WRITE 42 "exit\n"
Mecocoa -> AW1 COT_WRITTEN 42 "5"
Mecocoa -> AW1 COT_EXIT 42
~~~

COT_WRITE 的内容为终端输入，回车、退格和 Ctrl+C 遵循现有串口终端规则。输入队列满时返回实际接收字节数，剩余字节可由主机继续发送。COT_WRITTEN 确认字节入队，命令执行结果通过 COT_DATA 表达。输出通知合并延迟由 OutputFlushDelayTicks 指定，当前为一个逻辑 tick。相邻格式化写入先在 VTTY 输出队列汇聚，再按内容上限分片发送，因此无换行的提示符也能显示。

COT_CLOSE 结束对应 cot 及其 VTTY 进程组。x86/x64 使用现有 sys_kill 投递 SIGKILL；H7 尚未接通信号投递，通过现有 Taskman::Exit 执行退出清理，并在 TTY 锁外逐个处理，避免退出时重复申请该锁。每轮处理次数有界，仍有关联进程时由已有通道检查继续清理。退出后、终端关联解除及剩余输出发完时发送 COT_EXIT。自然退出也通过 bindings 清空和已有通道定时检查识别。COT_EXIT 只携带 TID。只允许操作本连接创建的终端。

### 日志订阅

LOG_OPEN 创建日志 VTTY，LOG_OPENED 返回其 ID。每条连接最多一个日志订阅，重复开启返回 LOG_ALREADY_OPEN。系统格式化输出进入全局有界捕获队列，捕获回调只使用原子操作和固定存储；服务线程在已有通道检查或其他安全唤醒后发送协议消息。常规刷新周期约一秒。

~~~text
Host    -> AW1 LOG_OPEN 0
Mecocoa -> AW1 LOG_OPENED 7
Mecocoa -> AW1 LOG_DATA 7 "\x1B[36m[INFOR]Example\x1B[0m\n\r"
Host    -> AW1 LOG_CLOSE 7
Mecocoa -> AW1 LOG_CLOSED 7
~~~

原始系统文本保留颜色控制字节。终端输入输出通过 COT_DATA 传输，系统文本通过 LOG_DATA 传输。捕获队列由 LogChunkCount 个槽组成，当前为八个，每个最多 DistribPayloadCapacity 字节。格式化输出先写入一个 DistribPayloadCapacity 字节的汇聚区，填满或日志记录完成后再发布到队列，前缀、数值和正文等小片段共用同一槽位。汇聚区使用原子尝试占用，捕获路径无需等待或嵌套自旋锁。消费者只读取已发布的数据。实际队列已满或汇聚区被其他生产者占用时丢弃相应字节，通过 LOG_DROPPED <日志ID> "<丢弃字节数>" 报告。

### 结束与错误

~~~text
Host    -> AW1 BYE 0
Mecocoa -> AW1 BYE_ACK 0
~~~

BYE 开始清理本连接创建的 cot、相关终端进程及日志订阅。输出使用者解除关联并处理待发输出后，服务发送 BYE_ACK，再调用现有物理串口归还流程。原 chserial 结束，原 cot 提示符恢复。外部 chserial release 同样等待远程资源清理后答复。握手超时或协议发送失败也走该清理路径。

ERR 格式为 AW1 ERR <目标> "<原因>"。当前原因包括 BAD_FRAME、FRAME_TOO_LONG、BAD_TOKEN、NOT_READY、BAD_OPERATION、NO_SUCH_COT、NO_SUCH_LOG、LOG_ALREADY_OPEN、COT_LIMIT、NO_MEMORY 和 CREATE_FAILED。创建类请求超时后应先确认通道状态，避免直接重发产生多个终端。

### 最小手动验证

1. 串口 cot 输入 chserial distributed，看到 AW1 WAIT 0。
2. 依次发送 HELLO、READY、PING，确认 WELCOME、READY_ACK、PONG。
3. 发送 COT_OPEN，记下返回 TID，向该 TID 发送 "ls\n"，确认 COT_WRITTEN 和 COT_DATA。
4. 用 LOG_OPEN 获取日志 VTTY ID，触发一次现有系统日志，再用 LOG_CLOSE 关闭。
5. 发送 COT_CLOSE，确认 COT_EXIT；最后 BYE，确认原 cot 恢复。


## 手动验证

| 操作 | 预期结果 |
| --- | --- |
| 在串口 cot 执行 chserial status | 显示对应 UART 的名称、可用性、模式和 VTTY ID |
| 在 H7 的 XART1 cot 执行 chserial status，或显式指定 /.dev/uart-root/usart1 | 两种入口返回 usart1、同一个 VTTY ID 和串口状态 |
| 在同一串口前台执行 chserial distributed | 命令持续等待，收到 AW1 WAIT 0，原 cot 提示符停止出现 |
| 在图形终端执行 chserial status | 提示当前终端没有受支持的串口关联，使用 --device |
| 指定一个实际 UART 节点目录 | 返回该串口的状态 |
| 指定不存在的设备树路径 | 返回路径解析错误 |
| 指定 UART 的属性文件或其他设备 | 返回 -ENOTTY |
| 使用空路径、超长路径或 /.dev/ 外的路径 | 命令拒绝，服务端也独立校验 |
| 从另一终端以 --device 查询被接管的串口 | 显示 Distributed、原 VTTY ID、owner tid、接收字节数和丢弃计数 |
| 握手后发送 AW1 SYS_GET 0 加 LF | 返回 SYS_STATUS，版本为 1，内存字段与 free 命令使用相同口径，CPU 和温度为 `-` |
| SYS_GET 使用非零目标或携带内容 | 返回 BAD_OPERATION，原联结继续工作 |
| 在 WPF 系统消息页点击“刷新状态”，然后断开并重新联结 | 更新快照和接收时间；旧快照不带入新会话 |
| 握手后发送 AW1 PING 0 加 LF | 收到 AW1 PONG 0，rx bytes 按实际接收字节数增长 |
| 从另一终端再次接管同一节点 | 显示端口已被占用和原申请者 TID |
| 从图形终端显式接管兼任日志或默认终端的 COM1，然后触发普通日志 | COM1 停止输出普通日志，从图形终端仍可查询其状态 |

双终端归还验证使用串口 cot 作 A，另一个 root 终端作 B。PATH 为 B 在设备树中查到的同一个 UART 节点完整路径。

| 操作 | 预期结果 |
| --- | --- |
| A 执行 `chserial distributed`；B 执行 `chserial distributed --device PATH` | B 得到已占用和 A 的 owner TID，A 继续等待 |
| B 执行 `chserial release --device PATH`；A 在原提示符执行 `ls` | B 显示 port released；A 可输入命令，status 显示原 VTTY ID 和 Terminal |
| B 对已归还的同一端口再次执行 release | 显示 port is not claimed；A 的终端仍可输入 |
| 使用 /.dev/uart-root/uart@com2 接管，再通过原控制器路径查询、重复接管和归还 | 两个路径显示同一个占用者，重复接管被拒绝，归还后原 cot 恢复 |
| A 接管，B 查询 owner tid 并终止对应的 chserial 进程，等待一次正常检查，再查询 | 端口自动恢复原模式，B 可再次接管和归还 |
| A 握手后用 COT_WRITE 向新 cot 发送含转义回车或 Ctrl+C 的内容，再由 B 释放端口 | 输入按新 cot 的终端规则处理，原 cot 恢复，远程终端完成清理 |
| 非 root 终端尝试显式归还已接管的串口，然后由 root 重试 | 前者报告权限不足，owner 不变；后者归还成功 |
| 从图形终端接管原为 Debug 的 COM1，再从另一终端显式归还 | COM1 恢复 Debug 与原日志路由，COM2 可继续输入 |

x86/x64 应分别验证默认终端和显式路径。DevExt 使用 runtime_kind 标识运行对象种类，runtime 联合体在串口借用指针和 I2C 自有运行对象指针中选择一个成员。None 状态下不读取联合体成员，登记其他种类时拒绝覆盖，节点销毁仅在 I2C 状态删除运行对象。类型标记放在 rcc_state 后，以利用对齐空隙；两种运行对象共用一个指针槽，具体结构大小取决于目标 ABI。DeviceNode 布局随之变化，需要完整重建内核相关对象，避免旧对象文件使用旧偏移。VTTY 结构或查询协议发生变化时，需要同步重建 chserial 并更新启动介质中的应用。
