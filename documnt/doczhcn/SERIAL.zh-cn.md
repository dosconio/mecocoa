# 串口定位与状态查询

## 使用入口

串口由内核中的 SerialObject 管理。chserial 通过 COMM 向 Task_Distrib 发送请求，由服务定位串口并返回状态快照。

| 命令 | 含义 |
| --- | --- |
| chserial distributed | 探测 Task_Distrib 的 IPC 往返，收到 ProbeAck 后退出 |
| chserial status | 查询命令进程当前终端关联的物理串口 |
| chserial status --device PATH | 查询 PATH 指定的 /.dev 设备树节点 |

显式目标使用设备树中的实际节点路径。先查看 /.dev，再把串口节点目录的完整路径传给 --device。节点的 node-name、driver-name 等属性文件不能作为目标。下位机的 uart@com2 等节点名称和上位机 Windows 的 COM 编号分别描述各自的设备。

当前状态查询支持 x86/x64 内建 uart-8250 节点。STM32 的设备节点保存的是底层 UART 对象，其关联与查询将在接入该平台时实现。

## 对象关系

~~~text
显式路径 → VFS → DeviceTreeHandle → DeviceNode → binding.driver_data → SerialObject
当前终端 → ProcessBlock.focus_tty → vtty_type_t.device_node → DeviceNode
~~~

设备节点仍是硬件拓扑的来源。x86/x64 串口登记调用 RegisterPlatformDevice(name, "uart-8250", serial)，将 SerialObject 的借用指针存入 binding.driver_data。接收端同时校验 PlatformDevice 节点类型和 uart-8250 驱动名称，再解释该指针。

vtty_type_t.device_node 表示终端背后的设备节点。图形终端默认保存 nullptr。它是借用关联，不持有设备节点的所有权。内建 UART 在启动期完成登记，其节点和 SerialObject 的生命周期覆盖串口 VTTY。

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
5. 校验节点类型、驱动名和后端对象，读取串口状态，关闭文件。
6. 释放请求进程引用，再向原发送线程异步发送 QuerySerialAck。

Filesys::GetDeviceTreeNode 返回借用节点，不提供设备节点存活引用。当前串口查询依赖内建 UART 的静态生命周期。动态设备接入时，必须补充节点引用或拓扑同步，并在移除设备前清除所有 VTTY 反向关联。打开 VFS 文件和持有 vfs_lock 本身不能代替设备管理层的移除同步。

## 状态快照

DistribSerialInfo 中的数值字段使用 int32/uint32，包含以下信息。

| 字段 | 含义 |
| --- | --- |
| status | 零表示成功，负值表示 errno 错误 |
| name | 设备节点短名称，容量由 DistribSerialNameCapacity 定义，包含结尾 NUL，使用有界复制 |
| mode | 当前 SerialType，命令按枚举名称显示 |
| available | SerialObject 的硬件可用性标记 |
| has_vtty | 是否找到仍存活的关联 VTTY |
| vtty_id | has_vtty 为真时有效，取 vtty_type_t::id |

读取 VTTY 元数据时持有 console_waiters_mutex，回复中不暴露内核指针。VTTY ID 由位图分配，不能使用 vttys 链表下标代替。

available 表示下位机对 UART 的可用性判断，不表示上位机连接状态。当前 x86/x64 只给通过 SCR 探测的串口登记节点，未登记端口的显式路径会返回 -ENOENT。连接占用者、握手结果和心跳状态由后续接管逻辑管理。

## IPC 和资源约束

Probe/ProbeAck 和 QuerySerial/QuerySerialAck 分别配对。服务收到请求后继续通过 sysrecv 阻塞等待消息，异步回复允许命令尚未进入接收时先把回复排队。

chserial 发送请求后等待指定服务，检查 syscall 返回值、回复源 TID 和消息类型，再检查状态码。当前 COMM 不回填实际复制长度，接收缓冲每次初始化，查询参数仍需独立校验。

请求的地址字段使用当前进程架构的 stduint。命令和内核采用同一架构 ABI。它们是本机 IPC 数据，不是上位机线缆协议。

路径缓冲使用堆分配，避免把较长路径放在内核服务栈。读取用户路径、打开文件、访问终端元数据和回复 IPC 分别在各自的保护范围内完成。发送回复时不持有终端或文件系统互斥锁。

## 手动验证

| 操作 | 预期结果 |
| --- | --- |
| 执行 chserial distributed | 显示 Task_Distrib replied，并回到 cot |
| 在串口 cot 执行 chserial status | 显示对应 UART 的名称、可用性、模式和 VTTY ID |
| 在图形终端执行 chserial status | 提示当前终端没有受支持的串口关联，使用 --device |
| 指定一个实际 UART 节点目录 | 返回该串口的状态 |
| 指定不存在的设备树路径 | 返回路径解析错误 |
| 指定 UART 的属性文件或其他设备 | 返回 -ENOTTY |
| 使用空路径、超长路径或 /.dev/ 外的路径 | 命令拒绝，服务端也独立校验 |
| 连续查询不同串口，再执行探测命令 | 每个回复对应本次操作，服务继续接收请求 |

x86/x64 应分别验证默认终端和显式路径。VTTY 结构、查询协议或头文件发生变化后，需要重建对应内核和 chserial，并更新启动介质中的应用。
