# LS2K1000LA 教育派的 64 位 EDK II 与发行版启动验证

本文保留最初两份 ISO 的基线。图形设置移植后的 RELEASE 镜像、对应的 DDR 交接指令和实测结果见[新固件记录](MODERN-SETUP.md)。

## 已验证的 64 位 EDK II

两份系统的引导固件均为项目构建的板级 `UEFI.fd`。从实际测试件解析，复位指令跳到偏移 `0x2000` 的 SEC，其 TE 头机器码为 `0x6264`（LoongArch64）。从第二个固件卷解压出的 DXE Core 同样为 `0x6264`，PE 可选头魔数为 `0x020b`（PE32+）。两套原版系统都打印 `efi: EFI v2.7 by EDK II`。Alpine 从 `/sys/firmware/efi/fw_platform_size` 读到 `64`。板级 SEC 复用 PMON 来源的早期 DDR 初始化汇编，之后进入 EDK II 的 PEI、DXE 和 UEFI 启动管理器。

在已检查的公开固件目录、板卡项目、GitHub 仓库检索和教学包中，未找到其他板主发布且板型与来源可核实的 **LS2K1000LA 教育派 64 位 EDK II 整片读件**。[龙芯公开固件目录](https://github.com/loongson/Firmware)

## 找到的 PMON 参考件

两份公开 PMON 的内嵌设备树均报告 `loongson,LS2K1000_PAI_UDB_V1_5`。在 LoongsonLab 的 `ls2k` 模型中分别冷启动，两份都输出了版本信息并进入 `PMON>`。

| 来源及文件 | 串口报告的版本 | 长度（字节） | SHA-256 |
|---|---|---:|---|
| [社区 PMON 源码归档](https://github.com/loongson-community/pmon-ls2k1000la/blob/41760e8f600fd5cbdd3f34499b19c76e143e5380/zloader/gzrom-dtb.bin) 的 `zloader/gzrom-dtb.bin` | 5.0.3，2023-01-04 | 1,044,980 | `90c03c380f446efc8967eeb28d2c4a6ff814874a7578eb003b7e16b56d6777f3` |
| [LoongsonLab 教学包](https://github.com/LoongsonLab/2k1000-materials/releases/tag/qemu-static-20240126) 的 `qemu/share/qemu/gzrom-dtb-la2k.bin` | 5.0.2，2022-09-23 | 1,044,980 | `65837159d850ba0972110d66077ef79f4174d6628e39f70cfe9b0ee305981456` |

5 月教学包里包含同一份 5.0.2。两个 PMON 的设备树内容不同。将原文件尾部填充 `FF` 到 4 MiB 后，MD5 分别为 `61814418020d784d68f264b7f13c0a2c` 和 `46519935fbe3a066eaea048e1e589e54`。板主已经删除的 W25Q32 整片读件历史 MD5 为 `d1d3da6bcea4067bb5b67f54e1f3415d`。

在这次查到的社区源码、教学包、公开板卡项目和固件目录中，未找到能核实板型、容量和读出来源的其他板主 W25Q32 整片备份。旧款 2K 教育派镜像开头是 MIPS 指令。公开目录中其他 4 MiB 的 3A 系列和通用虚拟机固件也属于其他平台。[旧款教育派目录](https://mirrors.qlu.edu.cn/loongson/ls2k-edu/) · [龙芯固件目录](https://github.com/loongson/Firmware)

## 原版安装介质

两份 ISO 都核对了发布方的 SHA-256 清单。USB 存储以只读方式挂载；EDK II 从 USB 启动发行版自己的 GRUB，GRUB 从原盘读取内核和 initrd。板级 `UEFI.fd` 的 SHA-256 是 `2d81018b239818f4ed4a2bccf0d703f7b4722f24dc81c671ed4df28b3d8c1762`。

| 介质 | SHA-256 | 板级组合模拟实测 |
|---|---|---|
| Debian 14 forky，loong64，2026-12-11 的 d-i netboot `mini.iso` | `c0d090c3427fbd731fe1359369216f76d18392e45a7ef9dd34f1bfacbb28ed0d` | 原版 `7.3.8+deb14-loong64` 内核启动，两核上线。串口进入安装器，选择英语后进入地区选择页。[Debian 发布目录](https://d-i.debian.org/daily-images/loong64/daily/netboot/) |
| Alpine 3.25.0 Standard，loongarch64 | `4a5eeb5672b690cf7f537caec9b34678883a13dfbc911162cb4d33c878dd7455` | root 登录，`uname -rm` 返回 `7.3.7-1-lts loongarch64`，EFI 为 64 位，设备树报告教育派板名。[Alpine 发布目录](https://dl-cdn.alpinelinux.org/alpine/v3.25/releases/loongarch64/) |

同一组 ISO 在项目独立的 `QEMU_EFI.fd` / `QEMU_VARS.fd` 和标准 `virt` 机型上，也分别进入 Debian 安装器语言选择页和 Alpine root shell。

## 板级模型及边界

1. LoongsonLab 2024-01-26 版可加载发行版的 GRUB 和 EFI 内核。在 2024-05-26 版上，原版 Debian、Alpine 内核均执行到了用户空间的 PID 1，随后收到 SIGILL。Debian 的异常 PC 对应原盘动态加载器偏移 `0x1a5d0` 的 `vld`。单独的 ISA 探针读得该模型 CPUCFG2 为 `0x60c20f`，LSX 位为零，执行 `vldi` 触发 INE。龙芯的 LA264 指令集表列出 LSX。后续模拟器修复过移位、页表遍历和 TLB 回填。[3 月修复](https://github.com/LoongsonLab/2k1000-materials/releases/tag/qemu-2k1000-20240331) · [5 月修复](https://github.com/LoongsonLab/2k1000-materials/releases/tag/qemu-static-20240526) · [龙芯工具链说明](https://www.loongnix.cn/zh/toolchain/2023/06/15/toolchain-loongarch-gcc8.3-gnu-linux-rc1.2-released/)
2. 为测发行版用户空间，组合模拟使用两进程。原版 1 月模型在教育派固件的 DDR 子程序返回处停下。带 LSX 的 QEMU CPU 接续同一份固件。交接时核对 32 个通用寄存器、PC 和完整 2 GiB RAM 的 SHA-256。后段采用 LA464 的指令翻译，关闭 LASX 和硬件非对齐访问，保留 LSX。板上外围寄存器访问转给厂商设备模型，SPI、串口、中断和 USB PCI/DMA 则由后段模型提供。这个实验验证的是固件交接、USB 引导和操作系统软件链。
3. 固定的 QEMU 8.2 开发版本在译码 128 位 `vbsrl.v` 时误检查 256 位向量使能。原版 Debian libc 在该指令上触发 ASXD，记录的指令字为 `0x728e8800`。复现补丁改为按实际操作数宽度检查。修正后，Debian 安装器通过了语言和地区交互测试。板级固件和两份 ISO 的哈希保持上表数值。[模拟器基线](https://github.com/foxsen/qemu-up/tree/56ee772cd2a26de6b6f96afc74f5084a8b9b45fe) · [补丁](../os/distro-test/qemu.patch)
4. 测试不写入实体 NOR 或安装目标盘。上电、实物 DDR 训练、HDMI、实际 USB 控制器、落盘安装和安装后重启仍待教育派实物验证。

## 复跑

在 Linux 构建机准备 Python 3.11 或更高版本、C 编译器、Meson、Ninja、GLib、pixman、libfdt 和 QEMU 构建依赖。准备上表的两份 ISO、板级固件及 1 月教学包里的 `qemu-system-loongarch64`。Debian daily 会轮换，复现须使用记录的哈希。脚本验证两个固件卷的结构、首个 1 MiB 复位窗口的哈希、供体及 ISO 哈希。DDR 交接位置与已核对的复位代码绑定，每次结果另存完整固件哈希。每次使用新的输出目录，预留至少 5 GiB 临时空间。

```sh
os/distro-test/build-fixture.sh "$PWD/edu-qemu"
python3 os/distro-test/run.py debian \
  --fixture edu-qemu/build/qemu-system-loongarch64 \
  --donor qemu/bin/qemu-system-loongarch64 --firmware UEFI.fd \
  --iso mini.iso --output result-debian
python3 os/distro-test/run.py alpine \
  --fixture edu-qemu/build/qemu-system-loongarch64 \
  --donor qemu/bin/qemu-system-loongarch64 --firmware UEFI.fd \
  --iso alpine-standard-3.25.0-loongarch64.iso --output result-alpine
```

脚本自动在 Debian 安装器选择语言，在 Alpine 登录并读取版本、EFI 位宽、设备树板名和在线 CPU。每个输出目录保留 `uart.log`、`ddr.log` 和寄存器及 RAM 交接校验记录 `checkpoint.txt`。

## 复跑像素分频与 Buildroot

使用前面构建的 `edu-fixture`、同一份 1 月版厂商模型和板级 RELEASE。Buildroot 磁盘由仓库的 `os/buildroot/build.sh` 生成，包含 EFI stub 和内置根文件系统。运行程序以只读方式连接 USB 介质，并在 `checkpoint.txt` 中记录本次介质和完整固件的 SHA-256。

```sh
python3 os/distro-test/test-pixel-dividers.py \
  --fixture edu-qemu/build/qemu-system-loongarch64 \
  --donor qemu/bin/qemu-system-loongarch64 --firmware UEFI.fd \
  --output result-pixels
python3 os/distro-test/run.py buildroot \
  --fixture edu-qemu/build/qemu-system-loongarch64 \
  --donor qemu/bin/qemu-system-loongarch64 --firmware UEFI.fd \
  --disk ls2k-buildroot.img --output result-buildroot
```

第一项在实际固件执行 SEC 后读取两个分频寄存器，并独立验证不同宽度的写入和复位。第二项登录 Buildroot，在来宾内核中读取板名、EFI 位宽和两个分频值，同时检查时钟驱动的告警。原厂单进程对照可用 README 中的 `scripts/test-qemu.py ls2k` 命令复跑。

## OpenWrt 25.12.6

现代设置前端的板级 RELEASE（SHA-256 `a994e4407c760db4118632890d2189a51c774c38e60275c592280dd4b8e90286`）从官方 ext4 EFI 磁盘的默认菜单进入了 OpenWrt root shell。它通过 EFI 设备树识别教育派，两个模拟 CPU 在线，ubus 可查询系统信息。板载 SPI0 在这个通用内核中未绑定驱动。启动介质的 USB 控制器由组合模型提供。[测试详情](MODERN-SETUP.md#openwrt-原版-efi-启动) · [OpenWrt 官方镜像](https://downloads.openwrt.org/releases/25.12.6/targets/loongarch64/generic/)

先在 Linux 构建机准备前文的供体、组合模型和板级 RELEASE。以下命令使用一个新的工作目录保存原版磁盘和日志。运行器核对解压件的 SHA-256，并用一次性磁盘快照承接写入。

```bash
work=$(mktemp -d)
name=openwrt-25.12.6-loongarch64-generic-generic-ext4-combined-efi.img.gz
curl -fL "https://downloads.openwrt.org/releases/25.12.6/targets/loongarch64/generic/$name" -o "$work/$name"
(cd "$work" && echo "c19891f0c04073c5e1f8481a774e1589ef157801f943444b13d8665933c4ea0d  $name" | sha256sum -c -)
gzip -dc "$work/$name" > "$work/openwrt.img"
python3 os/distro-test/run.py openwrt \
  --fixture edu-qemu/build/qemu-system-loongarch64 \
  --donor qemu/bin/qemu-system-loongarch64 --firmware UEFI.fd \
  --disk "$work/openwrt.img" --output "$work/result"
```
