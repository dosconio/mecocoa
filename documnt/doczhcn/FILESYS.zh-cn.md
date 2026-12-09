# 文件系统



## 符号链接

符号链接保存目标路径文字。相对目标以链接所在目录为起点解析，绝对目标从根目录解析，允许跨挂载引用。创建链接不要求目标存在。当前 RootFs 支持创建符号链接，FAT 不支持；RootFs 中的链接可以引用 FAT 文件。

| 接口 | 声明位置 | 功能与返回值 |
| --- | --- | --- |
| `int symlink(const char* target, const char* linkpath)` | `<unistd.h>` | 在 linkpath 创建保存 target 的符号链接；成功返回 0 |
| `stdsint readlink(const char* path, char* buffer, stduint capacity)` | `<unistd.h>` | 读取链接保存的目标文字；返回复制的字节数，不附加 NUL；容量不足时截断 |
| `int lstat(const char* path, struct stat* info)` | `<sys/stat.h>` | 查询链接自身的属性；成功返回 0，类型可用 `S_ISLNK(info->st_mode)` 判断 |

上述接口失败返回 -1 并设置 errno。链接的 `st_size` 为目标文字的字节数。`readlink` 的 capacity 必须大于 0，对非链接对象调用返回 `EINVAL`。

`stat`、文件打开、执行和目录切换跟随链接，并检查解析路径的搜索权限及目标操作所需权限；`unlink` 和 `rename` 操作链接本身，`rmdir` 拒绝将链接作为待删除目录。目标不存在时，`stat` 和不含 `O_CREAT` 的 `open` 返回 `ENOENT`，`lstat` 和 `readlink` 仍可查询链接；`O_CREAT` 可创建缺失的目标，`O_CREAT|O_EXCL` 在链接名称已存在时返回 `EEXIST`。

单次路径解析最多跟随 40 次链接，超限返回 `ELOOP`。目标文字和展开后的待解析路径最长 511 字节，单个名称最长 63 字节；超限返回 `ENAMETOOLONG`。RootFs 中的链接随系统重启丢失。

当前目录枚举结果仅区分目录与非目录，`readdir` 对非目录项返回 `DT_UNKNOWN`；需要确定普通文件、符号链接等具体类型时，应通过 `lstat` 查询。

## 硬链接

RootFs 支持同一挂载内普通文件和符号链接的硬链接。多个名称引用同一个文件对象，共享内容、大小、权限和属主；分别 open 的文件偏移仍独立。硬链接不保存目标路径文字，也不会因原名称改名而失效。

`int link(const char* oldpath, const char* newpath)` 声明于 `<unistd.h>`。成功返回 0，失败返回 -1 并设置 errno。newpath 必须不存在；oldpath 最后一级是符号链接时，创建该符号链接自身的硬链接，路径前缀中的符号链接正常解析。不同目录中的符号链接硬链接各自以所在目录解释其相对目标。

创建要求源路径可搜索、目标父目录可写且可搜索，不要求源文件可读。目录硬链接返回 `EPERM`，目标已存在返回 `EEXIST`，跨挂载返回 `EXDEV`，只读挂载返回 `EROFS`，同挂载但后端不支持时返回 `EOPNOTSUPP`，链接数达到上限时返回 `EMLINK`。

unlink 只删除一个名称。最后一个名称删除后，已有 fd 和映射仍保留原对象；最后一个引用释放后回收。rename 移动源名称不改变其链接数，覆盖目标只移除目标的一个名称；两个名称已经引用同一个对象时，rename 成功且保留两个名称。所有 RootFs 数据随系统重启丢失。

### 链接数查询

`stat/fstat/lstat` 的 `st_nlink` 使用标准类型 `nlink_t`。用户态 `struct stat` 不包含项目扩展有效位；需要确认当前后端是否提供真实链接数时，使用完整 PROP 快照中的 LinkCount 有效位。当前 RootFs 已提供真实值，其他后端的链接数仍待补齐，不能将其占位零值解释为真实的零链接数。

| 对象状态 | 链接数 | 完整 PROP 的 LinkCount 有效位 |
| --- | --- | --- |
| RootFs 新建普通文件、符号链接 | 1 | 1 |
| RootFs 目录 | 2＋直接子目录数 | 1 |
| RootFs 文件最后一个名称已删除，仍持有有效 fd | 0 | 1 |
| 当前尚未提供真实链接数的后端或对象 | 不可据占位值判断 | 0 |

dup、fork、open 和 mmap 增加对象引用，不增加名称数量。未知链接数与真实的零链接数通过有效标记区分。链接数使用 32 位无符号计数；目录的基础计数 2 也计入该上限，达到上限后不能继续增加。

## 权限组匹配

普通权限按 owner、group、other 顺序选中一类后检查：UID 与属主匹配时只使用 owner 位，否则当文件 GID 与进程主 GID 或附加组匹配时使用 group 位，其余使用 other 位。已选中的权限不足不会回退到下一类。UID 0 继续沿用现有 mode 豁免，挂载只读和 no_execute 限制单独检查。VFS 使用 Userman 提供的凭据快照和 HasGroup，不读取账户表，也不在 VFS 锁内取得进程凭据锁。

附加组统一作用于路径逐级搜索、打开、执行授权和父目录修改检查，以及 chmod/chown 的组成员判定；文件映射仍沿用打开 fd 时取得的能力与已记录的映射权限上限。新对象默认属组仍为创建者主 GID，setgid 父目录继续决定组继承，不从附加组中任意挑选。组接口及检查示例见 MULTIUSER.zh-cn.md。

## set-ID 执行

RootFs 上的原生静态 ELF 和 x86 ET_EXEC 动态 ELF 支持 setuid（04000）和 setgid（02000）：成功执行后，有效 UID/GID 分别取文件属主/属组，保存身份取执行后的有效身份；真实身份和附加组保持不变。内核提交前执行失败不改变原身份及映像；动态解释器启动后，库加载或重定位失败会终止新程序，不恢复旧映像。符号链接按最终目标文件处理，脚本不应用 set-ID。

挂载策略 `no_set_id` 独立于 `no_execute`。当前 RootFs 允许 set-ID，其他挂载默认禁止；禁止时仍可普通执行，但忽略 set-ID 位。动态 PIE 和 ELF64 的 set-ID 执行尚未启用；普通动态 ELF 保留现有支持范围。noMMU 当前不启用改变有效身份的 set-ID 加载。

x86 动态解释器核对 `AT_SECURE`、真实及有效 UID/GID。当前显式信任调用者提供的 `VRPATH`，按现有顺序查找共享库，并保留回退搜索；set-ID 执行也不限制其指向的目录或库属主。`AT_SECURE` 当前不表示已过滤环境或限定可信库位置。组合后的库路径须能放入 256 字节缓冲区（含结尾 NUL），过长则加载失败。

非特权进程修改普通文件内容或截断时清除 setuid/setgid 位；可写共享映射在写故障及脏页写回时执行清位。有效 UID 改变、重新设置 set-ID 位时，会重新保护共享文件映射，后续写入重新经过检查。私有映射修改不改变原文件。属主或属组修改仍清除这两个特殊位。

以 root 在已存在且允许 UID 1000 搜索的 RootFs 目录下运行：

```sh
mkdir /setidcheck
chmod 0755 /setidcheck
test_fileop --setid /setidcheck
test_fileop --setid-dynamic /setidcheck
```

基础目录须已存在，并允许 UID 1000 搜索。静态测试默认使用 `VRPATH/apps/test_fileop`，动态测试默认使用 `VRPATH/apps/testso`；也可追加第三个参数指定完整源路径。须同步更新内核、动态解释器、用户库、testso 和 test_fileop。

测试分别在基础目录的 `setid-<PID>` 或 `setid-dynamic-<PID>` 下创建文件，结束后删除。动态测试分别检查普通执行、仅 setuid、仅 setgid、同时设置两位时的身份及辅助向量，检查临时降权、恢复、永久降权，以及过长库路径导致的新程序退出。两项测试均检查内核提交前失败保留身份，以及写入、截断和共享映射清位。

## Sticky 目录

目录设置 sticky 位（01000，例如 01777）后，删除或移走其中的条目，除父目录写入和搜索权限外，还要求调用者为 root、父目录属主或该条目属主；同组和附加组成员没有额外豁免。sticky 不限制创建新条目或按文件权限读写内容。改名到不存在的目标只检查源端 sticky；覆盖已有目标还检查目标父目录的 sticky 与旧目标属主。

## 删除空目录

`rmdir(path)` 仅删除空目录，成功返回 0，失败返回 -1 并设置 errno。RootFs 和 FAT 支持；目录仍有文件或子目录时返回 ENOTEMPTY，根目录和挂载点返回 EBUSY，末尾分量为 `.` 或 `..` 返回 EINVAL。删除要求父目录写入和搜索权限，并遵守 sticky 与只读挂载规则。其他后端默认不支持。

已打开的目录 fd 保留原 inode，删除后枚举返回结束，fstat 仍可查询基本属性；同名重建是独立对象。cwd 所在目录被删除后，相对路径和 getcwd 返回 ESTALE，可通过绝对路径切换到有效目录；当前不支持从已删除 cwd 执行 `cd ..`。原对象在最后一个引用释放后回收。

## 查询文件属性

`stat(path, &info)` 跟随软链接查询目标属性，`lstat(path, &info)` 查询链接自身，`fstat(fd, &info)` 查询已打开文件描述符关联的 inode。成功返回 0，失败返回 -1 并设置 `errno`。

| 查询或操作 | 权限要求与结果 |
| --- | --- |
| `stat("/a/b", &info)` | 要求经过的目录允许搜索，无需目标文件的读、写或执行位 |
| 目标普通文件权限为 `0000` | 父目录可搜索且路径存在时，`stat` 可以成功 |
| 路径中的目录不允许搜索 | 非 root 查询返回 `EACCES`，UID 0 沿用普通权限位豁免 |
| 查询目录本身的属性 | 检查路径前缀的搜索权限，最终目录本身无需可读 |
| 读取文件内容 | 打开时需要文件读取权限，与查询属性分别检查 |
| 列出目录内容 | 需要能沿路径找到目录，并以可读方式打开该目录 |
| `fstat` 查询 `O_WRONLY` fd | 可以成功，无需将文件重新以只读方式打开 |
| 文件 unlink 后查询原 fd | fd 有效时仍可查询原 inode 的基本属性 |
| 卸载后查询仍有效的 fd | 使用文件引用保留的 inode 和挂载状态取得基本属性 |
| 只读或禁止执行挂载 | 挂载限制不阻止属性查询 |

`stat` 直接查询 VFS，不消耗临时文件描述符，也不会为了查询而打开、读取或截断文件。`fstat` 保留 inode 引用后读取属性快照；查询期间另一个线程关闭 fd，不会使已保留的 inode 失效。

## 返回字段

| 字段 | 含义与来源 |
| --- | --- |
| `st_size` | inode 记录的文件大小 |
| `st_mode` | 文件类型和权限位 |
| `st_uid` | inode 的属主 UID |
| `st_gid` | inode 的属组 GID |
| `st_dev` | 所属 VFS 文件系统实例编号，打开的 fd 在卸载后仍保留原值 |
| `st_ino` | VFS inode 编号，与 st_dev 一起标识文件；同一 inode 的硬链接共享编号 |
| `st_nlink` | 链接数；当前 RootFs 提供真实值，其他后端仍有支持限制 |
| `st_rdev` | 字符或块设备代表的运行期设备编号；其他对象为 0 |
| `st_atim/st_mtim/st_ctim` | 访问、内容修改、状态变更的 UTC 秒与纳秒；ctime 不是创建时间 |
| `st_blksize/st_blocks` | 建议 I/O 大小、按 512 字节计的实际数据分配量；不等同于文件长度 |
| `st_mtime` | `st_mtim.tv_sec` 的兼容名称；无有效修改时间时为 0 |

VFS 通过后端 `permit` 读取原生权限，缺少的字段保留挂载或设备策略。UDF 使用有效的原生 UID/GID/mode；FAT 保留挂载合成的 UID/GID 和基本 mode，并用磁盘只读属性限制写权限，普通可写属性不会额外授予挂载默认值以外的写权限。管道、socket 和设备可以通过有效 fd 查询已有 inode 的基本属性，管道大小沿用 inode 记录值。

未支持或尚无有效时钟的时间字段返回 0。完整属性查询遇到后端元数据读取错误返回 EIO，数值超出范围返回 EOVERFLOW；旧基本属性查询保留可选时间的兼容行为。stat、fstat、lstat 不因查询本身更新时间。

| 后端 | 时间与空间支持 |
| --- | --- |
| RootFs | 三种时间来自系统 UTC，当前精度为微秒；空间按数据缓冲容量统计，不含分配器开销和页缓存，缩短文件不保证立即释放容量 |
| FAT | 访问时间精度为一天，修改时间为两秒；按挂载时的本地时间偏移转换 UTC；空间按实际簇链统计 |
| ISO9660 | 提供有效的记录修改时间；单区段文件按逻辑块统计数据分配量，多区段分配量暂不报告 |
| UDF | 提供有效的原生访问、修改、状态变更时间及秒以下部分；空间使用记录的逻辑块分配量 |

FAT 没有原生 Unix ctime，仅保留本次挂载期间观察到的状态变更，重挂后不保证恢复。解除链接后，有效 fd 仍保留原对象时间，并继续反映读写操作。只读挂载不写回访问时间。共享映射按脏页处理批次更新时间，fstat 可在解除映射前观察修改；私有映射写入不修改原文件的 mtime、ctime。

`fstatat(dirfd, path, &info, flags)` 查询指定目录中的相对路径。`AT_FDCWD` 表示当前工作目录，绝对路径忽略 dirfd；flags 为 0 时跟随最后一个符号链接，`AT_SYMLINK_NOFOLLOW` 查询链接自身。无效目录 fd 返回 EBADF，普通文件 fd 作为相对路径起点返回 ENOTDIR，非法 flags 返回 EINVAL，空路径返回 ENOENT。

## 常见错误

| errno | 含义 |
| --- | --- |
| `EBADF` | fd 无效、已关闭或没有关联 inode |
| `ENOENT` | 路径为空或目标不存在 |
| `EACCES` | 路径中的目录不允许搜索 |
| `ENOTDIR` | 路径前缀不是目录，或普通文件后带有 `/` |
| `ENAMETOOLONG` | 路径或单个分段超过当前支持的长度 |
| `ESTALE` | 相对路径使用的工作目录已失效 |
| `EFAULT` | 用户路径或结果缓冲区无法访问 |
| `EOVERFLOW` | 返回的 UID/GID 无法用用户态类型表示 |
| `ELOOP` | 路径解析跟随软链接的次数超过上限 |
| `EINVAL` | 对普通文件调用 `readlink`，或传入无效参数 |
| `EOPNOTSUPP` | 当前后端不支持创建软链接 |

## PROP 接口与兼容

`PROP(object, output, query)` 使用第三参数选择查询方式。`ReadDescriptorLegacy` 查询 fd 并输出原 `file_proper_t`；`ReadDescriptor` 查询 fd 并输出包含 UID/GID 的 `file_status_t`；`ReadPath` 查询路径并输出同一扩展结果。旧调用第三参数为 0，对应 `ReadDescriptorLegacy`，内核按原结果长度复制。

新版共享 `struct stat` 增加 `st_uid/st_gid`，应用与 libc 应使用匹配的头文件和结构布局。MMU 和 noMMU 共用属性查询规则；noMMU 对无效地址的处理能力受现有平台内存访问机制限制。

扩展链接数查询使用 `file_status_links_t`，依次包含原 `file_status_t status`、`uint32 nlink` 和 `byte nlink_valid`。查询类型为 `ReadDescriptorLinks`、`ReadPathLinks`、`ReadPathNoFollowLinks`，分别供新 fstat、stat、lstat 使用。各结果结构和输出长度保持不变。查询项按功能重排后，查询编号以共享头文件为准；内核、用户库和应用需同步重建，不能混用旧查询编号。

完整查询 `ReadDescriptorFull/ReadPathFull/ReadPathNoFollowFull` 返回 `file_status_full_t`：所有属性采用固定宽度字段，valid 标记已实现的属性，dev、ino、rdev 为运行期身份，另有时间和空间字段；legacy_modified 保留结构位置，完整查询直接提供 UTC 时间。结构的存在不代表所有后端字段已经实现。旧结果结构的写入长度保持原值。

用户态采用标准 stat 字段和类型，移除 st_nlink_valid；st_atime/st_mtime/st_ctime 是对应 timespec 秒成员的兼容宏。内核、用户库及全部相关应用必须同步重建，不得混用旧结构或旧查询编号。文件系统和 inode 编号在本次运行期有效，不承诺卸载重挂或重启后不变。

## 目录枚举与位置

readdir 返回真实的 d_ino，d_type 标识条目自身的类型，不跟随最后一级符号链接。挂载点目录项的编号可以不同于 stat 跟随挂载后取得的根目录编号。d_off 是实现扩展的枚举位置标记，不是文件字节偏移。

dirfd 返回目录流关联的 fd；telldir 返回当前标记；seekdir 恢复同一目录流先前取得的位置；rewinddir 回到开头。修改目录后，旧标记不保证仍定位同一条目。实现可能通过重放目录项恢复后端游标，远距离恢复不保证常数时间。readdir 返回空指针时，errno 未改变表示结束，非零错误应由调用者另行检查；检查结束前应将 errno 清零。

完整目录读取通过 PROP 的 ReadDirectoryEntries，请求含 entries 地址和 capacity，成功返回条目数，0 表示结束；ControlDirectoryPosition 请求含 Get/Set 操作和 cookie。旧 ENUM 布局保持不变。

## 文件系统后端权限接口

`FilesysTrait::permit(void* handler, FilesysPermissionResult& result, bool set_or_get = false)` 为原生权限接口，false 表示读取，true 表示设置。调用方持有有效文件句柄，负责串行化后端访问，并在设置前检查调用者身份和挂载限制。

`result.fields.uid/gid/mode` 在读取时表示哪些返回字段有效，在设置时表示要求修改哪些字段。`result.mode_mask` 表示支持或要求修改的 mode 位，范围为 `07777`，不包含文件类型。零 UID、零 GID、零 mode 均是有效值。返回 true 表示成功，false 时通过 `result.status` 区分 Unsupported、ReadOnly、InvalidArgument、IoError、NoMemory。

| 后端 | 读取原生权限 | 设置权限 |
| --- | --- | --- |
| FAT 普通文件 | 返回只读属性对应的统一写权限开关，`mode_mask` 为 `0222`；UID/GID 无效 | 可以保存磁盘只读属性位；要求仅选择 mode，`mode_mask` 为 `0222`，写权限同时全部打开或全部关闭 |
| FAT 目录、根目录和已 unlink 的句柄 | Unsupported | Unsupported |
| UDF | 读取磁盘 UID/GID 和转换后的 mode；未指定的 UID/GID 对应字段无效 | 当前后端返回 ReadOnly |
| ISO9660 | Unsupported，当前未解码 Rock Ridge 权限 | ReadOnly |
| RootFs | 读取内存 inode 的 UID/GID/mode | 修改指定字段，保存于内存，重启后不保留 |
| DevFs | Unsupported，权限来自 VFS 设备策略 | Unsupported |
| 设备树文件系统 | Unsupported，权限来自 VFS 策略 | ReadOnly |

例如，设置 FAT 普通文件只读，需要将 `fields.mode` 设为 true、`mode_mask` 设为 `0222`、`mode` 的这三个位全部清零。清除只读属性则将这三个位全部置位。FAT 无法分别保存 owner/group/other 的写权限，也不保存 Unix 读、执行位或属主属组，不能直接把完整 `0644` 当作可持久化的 FAT 权限提交。

VFS 在路径授权和属性查询时读取并合并原生权限。不支持原生权限时使用已有默认值；读取失败返回错误。权限修改在后端成功后更新缓存 inode，后续路径检查与 `stat` 使用相同元数据。

UDF 位转换参考 [ECMA-167 对应的 Linux 定义](https://github.com/torvalds/linux/blob/master/fs/udf/ecma_167.h)，覆盖各类读写执行位以及 set-ID、sticky 标志。

## 修改权限和属主

libc 提供 `chmod(path, mode)`、`fchmod(fd, mode)`、`chown(path, owner, group)` 和 `fchown(fd, owner, group)`。成功返回 0，失败返回 -1 并设置 errno。路径形式检查目录搜索权限，fd 形式使用已经打开的 inode，不要求 fd 可写。

| 操作 | 授权规则 |
| --- | --- |
| `chmod/fchmod` | root 或文件属主可以修改 `0000..7777` 范围内的权限及特殊位，文件类型保持原值 |
| root 调用 `chown/fchown` | 可设置支持范围内的 UID/GID |
| 普通属主调用 `chown/fchown` | UID 只能保留原值，GID 可以保留原值或设为调用进程的主 GID、附加组成员 GID |
| owner 或 group 为 `-1` | 对应字段保持原值；二者均为 `-1` 时通过基本授权检查后直接成功 |
| 属主或属组修改 | 清除 setuid/setgid 位，指定字段和特殊位作为同一次后端请求提交 |
| 只读挂载 | 返回 `EROFS`，包括 root |
| 后端无法保存请求的权限 | 返回 `ENOTSUP`，不会仅修改缓存并报告成功 |

普通属主设置 mode 时，文件 GID 既不是调用进程主 GID、也不在其附加组中时，会清除请求中的 setgid 位。现有 fd 和文件映射保留此前授予的访问能力，权限修改影响后续打开与路径操作。

| 后端 | `chmod/fchmod` | `chown/fchown` |
| --- | --- | --- |
| RootFs | 支持，结果保存于内存 | 支持，结果保存于内存 |
| FAT | 完整 Unix mode 当前返回 `ENOTSUP` | 返回 `ENOTSUP` |
| ISO9660、UDF、设备树 | 返回 `EROFS` | 返回 `EROFS` |
| DevFs | 返回 `ENOTSUP` | 返回 `ENOTSUP` |

命令 `chmod [--] OCTAL_MODE FILE...` 接受八进制权限，例如 `chmod 0755 /home`。命令 `chown [--] OWNER[:GROUP] FILE...` 接受用户名、组名及十进制数字身份，例如 `chown user:user /home`、`chown user:1000 /home`；`:GROUP` 形式只设置属组。全数字 ID 无需存在账户记录，未知名称或格式错误在修改任何文件前报错。命令支持多个路径，逐项输出失败及 errno，任一项失败时退出状态为 1。ls 长格式优先显示用户名和组名，查无记录或查询失败时回退为数字。

PROP 的查询类型追加 `SetModeDescriptor`、`SetModePath`、`SetOwnerDescriptor`、`SetOwnerPath`。第二参数指向 `file_permission_request_t` 输入，包含 mode、uid、gid，原有三种属性查询布局保持有效。

授权和 `-1` 语义参考 [POSIX chmod](https://man7.org/linux/man-pages/man3/chmod.3p.html) 与 [POSIX chown](https://man7.org/linux/man-pages/man3/chown.3p.html)。当前文件状态查询尚未提供 ctime。

## 目录描述符相对操作

`openat(dirfd, path, flags, ...)` 与 `mkdirat(dirfd, path, mode)` 分别声明于 `<fcntl.h>`、`<sys/stat.h>`。相对路径以 dirfd 引用的目录为起点；`AT_FDCWD` 使用当前工作目录，绝对路径忽略 dirfd。目录改名后，原目录 fd 仍引用原对象。无效目录 fd 返回 `EBADF`，非目录 fd 返回 `ENOTDIR`。

`openat` 成功返回 fd；使用 `O_CREAT` 时必须传入 mode。`mkdirat` 成功返回 0，不占用用户 fd。创建均采用调用者有效身份、umask 和父目录 setgid 继承规则。失败返回 -1 并设置 errno。

`unlinkat(dirfd, path, flags)` 声明于 `<unistd.h>`：flags 为 0 时删除文件或符号链接，`AT_REMOVEDIR` 删除空目录，不跟随最终符号链接。`renameat(oldfd, oldpath, newfd, newpath)` 声明于 `<stdio.h>`，源、目标分别使用各自的目录 fd；跨挂载返回 `EXDEV`。两者成功返回 0，失败返回 -1 并设置 errno。

## 文件长度与访问检查

以下接口声明于 `<unistd.h>`，成功返回 0，失败返回 -1 并设置 errno。

| 接口 | 行为 |
| --- | --- |
| `truncate(path, length)` | 调整文件长度，跟随最终符号链接，需要目标文件的写权限 |
| `ftruncate(fd, length)` | 调整已打开文件的长度，要求 fd 可写，不改变当前文件偏移 |
| `access(path, mode)` | 使用真实 UID/GID 检查文件是否存在及访问权限 |
| `faccessat(dirfd, path, mode, flags)` | 相对目录 fd 检查；`AT_EACCESS` 改用有效 UID/GID |

长度不能为负数。缩短文件会丢弃尾部，增长部分读作零；硬链接和有效 fd 仍指向同一个文件。mode 可用 `F_OK`，或组合 `R_OK/W_OK/X_OK`；权限查询结果不保证后续操作必然成功。

## 文件截断与映射

`truncate/ftruncate` 和 `O_TRUNC` 会使新文件末尾以外的完整映射页失效，包括私有 COW 页面；再次访问产生 `SIGBUS`。EOF 所在的部分页面仍可访问，文件和共享缓存的尾部清零；文件重新增长后，已失效页面按当前文件内容重新加载。

普通写入不采用上述整页撤销规则，私有映射仍保留其隔离行为。当前 `SIGBUS` 投递接入 x86/x64；需要撤销现有页面、但平台尚未支持跨核 TLB 同步时，截断返回 `EOPNOTSUPP`。

## 创建属性与 umask

open 在 O_CREAT 时读取第三参数 mode，mkdir 使用传入的目录 mode。用户库、OPEN syscall 和 Fileman 将它传到 VFS；调用者必须提供 mode，不能再使用省略第三参数的 O_CREAT 调用。当前创建接口接受基础 rwx 位，初始权限为 `(mode & 0777) & ~umask`，特殊位不通过请求 mode 设置；setgid 父目录的继承由 VFS 单独处理。

进程默认 umask 为 0022，fork 和 EXEC 继承，EXET 与 su 保留。umask(mask) 返回旧值，只保留 mask 的 0777 位，不影响已有文件及 chmod。COTLAB 提供单独命令形式的内建 umask：无参数显示当前八进制掩码，带参数设置 000..777；不提供管道或重定向形式。

| 创建请求 | umask | RootFs 初始权限 |
| --- | --- | --- |
| 普通文件 0666 | 0022 | 0644 |
| 普通文件 0666 | 0077 | 0600 |
| 目录 0777 | 0022 | 0755 |
| 目录 0777 | 0077 | 0700 |

VFS 检查路径逐级搜索、父目录写入和搜索权限及只读挂载。RootFs 新对象的 UID 为创建者 UID，GID 通常为创建者主 GID；父目录有 setgid 时继承父目录 GID，新子目录同时继承 setgid 位。创建时先提交初始属性，再发布目录项，不通过创建后的 chmod/chown 补写。新对象的最终 mode 不反过来拒绝本次创建所获得的 fd，例如 O_WRONLY 创建 0400 文件仍可通过初始 fd 写入，关闭后再次打开则按 0400 检查。已存在文件忽略创建 mode，O_CREAT|O_EXCL 则返回 EEXIST。

`FilesysTrait::create(rostr fullpath, stduint flags, FilesysCreateParameter& parameter)` 将创建相关参数收拢为一个结构引用。成员按 handler、linkdest、attributes、exinfo 排列；exinfo 保留为可选通用扩展信息，不定义为父目录信息。

| 成员 | 约定 |
| --- | --- |
| handler | 调用前是父目录句柄；成功后替换为新对象句柄；失败时保留输入值 |
| linkdest | 可选链接目标，借用输入字符串，支持情况由后端决定 |
| attributes | 可选初始 UID/GID/mode，借用输入指针；需要保存的值由后端复制 |
| exinfo | 放在结构最后的可选通用扩展信息，具体含义和方向由后端约定；当前这些后端未使用 |

VFS 将父目录句柄放进 parameter.handler，将创建属性放进 parameter.attributes，成功后将 parameter.handler 保存到 inode，不再通过 void** 或 exinfo 传递父目录/结果句柄。FAT 在修改磁盘前分配输出句柄，失败路径释放该临时句柄且不改写输入 handler；这项约定不等于新增了 FAT 磁盘事务或崩溃恢复能力。

RootFs 接收并保存完整初始属性；FAT 不能保存逐文件 Unix 属性，保留挂载合成的 UID/GID/mode 与原生只读属性，不伪造逐文件权限缓存。只读文件系统仍拒绝创建。接口迁移同步覆盖 FAT、ISO9660/UDF、RootFs、DevFs、设备树和 x86 引导加载器中的 FAT 桩实现；这是原生 C++ 文件系统接口变化，不改变 OPEN/UMSK 的用户态 syscall ABI。

RootFs 支持内存文件和目录创建、文件读写、截断、稀疏写入零填充、普通文件 unlink，以及现有 VFS 规则下的改名。文件内容和元数据由 inode 所有的句柄保存，删除名称后打开的 fd/映射仍保留原对象，最后一个 inode 引用释放时回收内存；同名重建得到独立对象。支持空目录删除及同挂载内覆盖改名：普通文件与符号链接可相互覆盖，目录仅可覆盖空目录；旧目标的 fd/映射继续保留原对象，最后引用释放后回收。支持内存符号链接，具体用法见“符号链接”。所有数据随本次启动结束而丢失。

这批修改需要重新构建内核、Unisym 文件系统代码、用户库、COTLAB 和应用（包括 Rust mcca-rt 的创建调用）；仅更新内核会使旧创建调用继续传入空 mode，不能据此验证新权限语义。MMU/noMMU 共用创建与掩码逻辑，noMMU 原本未实现的进程启动能力保持其现有范围。

### OPEN 参数与 Fileman 请求

OPEN 的三个参数依次为路径指针、flags、mode；编号仍以 include/syscall.hpp 为准。没有 O_CREAT 时第三参数忽略，可以传 0；有 O_CREAT 时必须传入 mode，0 表示请求 0000 权限，不能作为缺省权限标记。

用户库 open(path, flags, ...) 只在 O_CREAT 时读取可变参数 mode。当前 mode_t 为 32 位无符号类型，权限宏可直接用于创建调用；显式写数值时也可使用 C++ 的 `mode_t(0666)` 或 C 的 `(mode_t)0666`。mkdir(path, mode) 经 O_CREAT|O_EXCL|O_DIRECTORY 传递目录 mode。fopen、shell 输出重定向和文件复制使用普通文件请求权限 0666，mkdir 通常请求 0777。

FilemanMsg::OPEN_FILE 的消息布局为四个机器字：flags、调用线程 TID、路径指针、mode。syscall 与 Devsman 的内部打开请求均使用此布局，mode 不是用户缓冲区指针。Fileman 按调用进程取得 UID/GID 和 umask 的一致快照；创建父目录的搜索、写入权限及只读挂载由 VFS 检查。

成功返回非负 fd，失败返回负 errno，用户库转换为 -1 并设置 errno。OPEN 第三参数已启用，依赖此前省略 mode 或传 0 表示默认权限的创建调用必须迁移。需要同步重建内核、Unisym、用户库、COTLAB 和应用；不能只替换内核后继续使用旧创建调用验证。

### UMSK 参数

UMSK 第一参数为新 mask，第二、第三参数不使用，建议传 0。保存值为 mask&0777，成功返回修改前的掩码；调用时没有当前进程则返回 -ESRCH。正常用户程序不需要特权即可修改自己的 umask。libc 声明为 `mode_t umask(mode_t mask)`，位于 sys/stat.h。

COTLAB 无参数显示 umask 时使用 umask(0) 后恢复旧值，是两个调用，不能当作多线程程序的原子查询接口。独立子程序调用 umask 不会修改父 shell。

建议在重新打包并启动的新内核下，以 root 创建独立测试目录，避免修改整个 /home 的属性。以下命令中的 permcheck 应使用本次启动尚未存在的目录名：

```sh
mkdir /home/permcheck
chown user:user /home/permcheck
chmod 0700 /home/permcheck
su user
cd /home/permcheck
whoami
id
umask
```

预期 whoami 为 user，UID/GID 为 1000，尚未调整过的默认 umask 为 0022。后续创建和权限拒绝检查都在这个普通用户 shell 中进行；root 会绕过普通 mode 检查，不能用 root 验证拒绝访问。

再执行：

```sh
umask 0077
echo private > private.txt
mkdir private-dir
umask 0022
echo shared > public.txt
mkdir public-dir
echo more >> private.txt
ls -l .
```

RootFs 上 private.txt 应为 user:user、0600，private-dir 应为 user:user、0700，public.txt 应为 user:user、0644，public-dir 应为 user:user、0755；改变 umask 并追加写入后，原有 private.txt 权限仍为 0600。进一步验证初始只读 mode 的可写创建 fd、关闭后重开授权、已有文件 O_EXCL、普通文件删除后持有 fd 的读取，以及 setgid 目录的组继承。以上为待运行验证项，不代表已完成运行测试。

普通用户下再执行 `chmod 0400 public.txt`、`echo denied > public.txt`、`cat public.txt`：重定向应报打开失败，cat 仍能读取原内容，说明已有文件没有被 O_CREAT 的 mode 重新授权或截断。之后用 `chmod 0600 public.txt` 恢复。再次执行 `mkdir private-dir` 应报已存在，原目录保持不变。上述失败是预期的负面检查。

## 系统调用参数

系统调用编号及参数枚举定义于 `include/syscall.hpp`。下表列出 OPEN、MOVE、PROP 和 UMSK 的参数布局；成功返回对应结果，失败返回负 errno。libc 接口将错误转换为 -1 和 errno。

| syscall | 参数 1 | 参数 2 | 参数 3 |
| --- | --- | --- | --- |
| OPEN | 路径地址 | flags | 创建 mode，无 O_CREAT 时忽略 |
| MOVE：改名 | 旧路径地址 | 新路径地址 | file_move_operation_t::Rename（0） |
| MOVE：软链接 | 目标文字地址 | 链接路径地址 | file_move_operation_t::CreateSymlink |
| MOVE：硬链接 | 源路径地址 | 新名称路径地址 | file_move_operation_t::CreateHardlink |
| PROP：stat | 路径地址 | file_status_t 输出地址 | file_property_query_t::ReadPath |
| PROP：lstat | 路径地址 | file_status_t 输出地址 | file_property_query_t::ReadPathNoFollow |
| PROP：readlink | 路径地址 | file_readlink_request_t 输入地址 | file_property_query_t::ReadLink |
| PROP：扩展 fstat | fd | file_status_links_t 输出地址 | file_property_query_t::ReadDescriptorLinks |
| PROP：扩展 stat | 路径地址 | file_status_links_t 输出地址 | file_property_query_t::ReadPathLinks |
| PROP：扩展 lstat | 路径地址 | file_status_links_t 输出地址 | file_property_query_t::ReadPathNoFollowLinks |
| PROP：完整 fstat | fd | file_status_full_t 输出地址 | file_property_query_t::ReadDescriptorFull |
| PROP：完整 stat | 路径地址 | file_status_full_t 输出地址 | file_property_query_t::ReadPathFull |
| PROP：完整 lstat | 路径地址 | file_status_full_t 输出地址 | file_property_query_t::ReadPathNoFollowFull |
| PROP：fstatat | file_status_at_request_t 输入地址 | file_status_full_t 输出地址 | file_property_query_t::ReadPathAt |
| UMSK | 新掩码 | 0 | 0 |

fstatat 请求依次包含 `int directory_fd`、`const char* path`、`int flags`；字段布局按目标平台共享头文件使用。

readlink 请求依次包含 `char* buffer` 和 `stduint capacity`；返回复制字节数，不补 NUL。PROP 属性结果按查询类型使用 file_status_t、file_status_links_t 或 file_status_full_t，不能拿 struct stat 代替。直接调用程序应使用与内核匹配的共享头文件。
