# STM32MP135 OpenEdv：ARM32 用户库和应用构建

在 Mecocoa 根目录执行，提前设置 `uobjpath`、`uincpath`、`ulibpath` 环境变量：

```sh
make -f accmlib/accma32.clang.make cpu=ca7
make -f subapps/Makefile.clang.a32 cpu=ca7
```

使用 Cortex-A7、Thumb、VFPv4-D16、hard-float ABI。
需要 LLVM 的 clang、clang++、llvm-ar、ld.lld，以及用于定位 libgcc 的 arm-none-eabi-gcc。

| 内容 | 目录 |
|---|---|
| 用户库构建产物 | `$uobjpath/accm-a32-ca7` |
| 用户 ELF 应用 | `$uobjpath/sapp-a32-ca7` |
| crt0.o、libc.a | `accmlib/sysroot/usr/lib/armv7a-mcca-eabihf` |

CA7 用户库采用非 PIC 编译，应用静态链接为固定虚拟地址的 ET_EXEC，不依赖 libc-pic.a 或共享库。
默认映像基址为 `0x00400000`，可以用 `MCCA_IMAGE_BASE` 覆盖，无需新增链接脚本。

不指定 `cpu` 时默认构建 CM7 和 CA7。清理当前目标：

```sh
make -f accmlib/accma32.clang.make cpu=ca7 clean
make -f subapps/Makefile.clang.a32 cpu=ca7 clean
```

清理只删除 CA7 构建目录，不删除安装到 sysroot 的文件。
目前这些命令负责生成用户 ELF；MP13 从 SD 加载 ELF、程序启动与退出仍需后续接入验证。
用户库已提供 `__sigrestorer` 入口，A-profile 内核信号现场恢复尚未接入。
