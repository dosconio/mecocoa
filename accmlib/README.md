sysroot/usr/include should be in $uincpath/c/ISO_IEC_STD

# ARM32

在 Mecocoa 根目录执行，提前设置 uobjpath、uincpath、ulibpath 环境变量：

```sh
make -f accmlib/accma32.clang.make
make -f subapps/Makefile.clang.a32
```

两条命令默认分别构建 CM7 和 CA7。指定 cpu=cm7 或 cpu=ca7 可以只构建一种目标。

| 内容 | CM7 | CA7 |
|---|---|---|
| CPU/FPU | cortex-m7 / fpv5-d16 | cortex-a7 / vfpv4-d16 |
| 库构建目录 | $(uobjpath)/accm-a32-cm7 | $(uobjpath)/accm-a32-ca7 |
| 应用输出目录 | $(uobjpath)/sapp-a32-cm7-pi | $(uobjpath)/sapp-a32-ca7 |
| 应用链接方式 | PIE，使用 libc-pic.a | 固定虚拟地址静态 ELF，使用 libc.a |
| sysroot 库目录 | accmlib/sysroot/usr/lib/armv7em-mcca-eabihf | accmlib/sysroot/usr/lib/armv7a-mcca-eabihf |

两种目标均使用 Thumb 和 hard-float ABI，用户程序必须选择匹配的 CPU/FPU 和 sysroot。

CM7 库构建目录包含普通/PIC 对象及依赖文件，以及 liba32.a、liba32-pi.a、liba32.so；
sysroot 中安装 crt0.o、libc.a、libc-pic.a，共享库只生成在库构建目录。
CA7 只构建非 PIC 对象和 liba32.a，安装非 PIC 的 crt0.o 和 libc.a，不再生成 PIC 库或共享库。
CA7 应用默认映像基址为 0x00400000，可通过 MCCA_IMAGE_BASE 覆盖，无需新增链接脚本。
应用构建还需要 arm-none-eabi-gcc，以匹配的 CPU/FPU 参数定位 libgcc。

```sh
make -f accmlib/accma32.clang.make clean
make -f subapps/Makefile.clang.a32 clean
make -f accmlib/accma32.clang.make cpu=ca7 clean
make -f subapps/Makefile.clang.a32 cpu=ca7 clean
```

默认 clean 清理两种目标的构建目录；指定 cpu 后只清理该目标，已安装的 sysroot 库不删除。
旧 accm-a32、sapp-a32-pi、sapp-a32-ca7-pi 目录不再使用，以上命令不会删除它们。
已有 CA7 PIC/共享库文件不会自动删除，新的 CA7 构建不再依赖它们。
CA7 应用构建接入不表示 MP13 的 SD、ELF 加载及全部系统调用已完成。
ARM32 用户库提供 __sigrestorer 调用入口，但 A-profile 内核的信号现场恢复仍待接入。

