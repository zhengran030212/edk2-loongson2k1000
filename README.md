# 龙芯教育派 LS2K1000LA 的 EDK II 固件

目标是从复位向量启动双核 LA264、2 GiB DDR3 的教育派，并通过串口或 HDMI 进入 UEFI。板主反馈历次发布镜像均未能在这块板上正常开机。2026-12 的复核已在龙芯发布的 `ls2k` 模型上用全功能镜像进入 UEFI Shell、跨两次冷启动读回变量，并引导 Buildroot 进入 Linux 登录终端。实体板上电、DDR 训练和 HDMI 图像仍待验证。[复核记录](docs/REVIEW.md)

同一份板级固件在组合模拟中从官方 OpenWrt 25.12.6 的 USB 磁盘进入 root shell，从原版 ISO 进入 Debian 安装器和 Alpine 登录终端。板型匹配的两份公开 PMON、模拟器差异及复跑命令见[发行版启动验证](docs/DISTRO-BOOT.md)。

2026-12-12 的[界面与 DDR3 复测](docs/DDR-LAYOUT.md)修复了小屏重叠、DDR 位宽、控制器参数和二级地址窗口。DEBUG 和 RELEASE 各在六种尺寸采集 174 张界面，独立 EFI 应用各完成两轮 1960 MiB 模型内存读写。

[蜂鸣器增强与五档听音](docs/BUZZER-PITCH.md)介绍了三段连续变调和独立 U 盘测试。上电一短声，进入启动管理器一长声。停顿后两短声表示早期致命错误，三短声表示早期异常。实板音量仍待确认。GPIO39 和公开 PMON 的对照见[上一版复测](docs/BUZZER.md)。

## 构建产物

| 文件 | 用途 |
|---|---|
| `UEFI.fd` | 板级全功能固件，长度 `0x360000`（3,538,944 字节），对应 W25Q32 的程序区 |
| `QEMU_EFI.fd` 和 `QEMU_VARS.fd` | `OvmfPkg/LoongArchVirt` 对照固件和配套变量模板，使用通用 `virt` 机型 |
| `ls2k1000-la.dtb` | 板级镜像内嵌的设备树 |

板级复位入口在前 1 MiB 内运行。SEC 用寄存器完成早期串口、PLL 和 DDR 初始化，对低段和高段执行两轮 31 点非缓存自检并验证临时栈，随后进入 C。PEI 在 DDR 中通过 SPI 指令读取 `0x100000` 处的压缩 DXE 卷。默认卷包含显示、USB、SATA、NVMe、设置界面和 Shell。程序区后保留 64 KiB 诊断区，最后 576 KiB 用于变量及其容错写区。[芯片布局与读回](docs/FLASHING.md)

## 在 Linux 构建机上复现

使用独立的 EDK II 检出、Python 3、GCC/G++、GNU make、GNU cpp、uuid 开发头文件、iasl、nasm、dtc、patch、Pillow 和 Noto Sans CJK。Ubuntu 上图形资源依赖为 `python3-pil fonts-noto-cjk`。以下命令从本仓库根目录开始，龙芯 GCC 14.2 / binutils 2.43 的 `bin` 目录应位于 `PATH`。[龙芯工具链](https://github.com/loongson/build-tools/releases/tag/2024.08.08)

```bash
port=$PWD
git clone --no-checkout https://github.com/tianocore/edk2.git ../edk2-ls2k
edk=$(cd ../edk2-ls2k && pwd)
git -C "$edk" checkout 73bff006efcef4fe2363b353b30769e12814ee8f
git -C "$edk" submodule update --init --recursive
scripts/prepare-edk2.sh "$edk"

cd "$edk"
export WORKSPACE="$PWD" PACKAGES_PATH="$PWD" EDK_TOOLS_PATH="$PWD/BaseTools"
export GCC_LOONGARCH64_PREFIX=loongarch64-unknown-linux-gnu-
make -C BaseTools -j"$(nproc)"
source edksetup.sh BaseTools
build -t GCC -a LOONGARCH64 -b DEBUG -n "$(nproc)" \
  -p Platform/Loongson/Loongson2K1000Pkg/Loongson2K1000Pkg.dsc
build -t GCC -a LOONGARCH64 -b DEBUG -n "$(nproc)" \
  -p OvmfPkg/LoongArchVirt/LoongArchVirtQemu.dsc
python3 "$port/tools/check_board_image.py" Build/Loongson2K1000Pkg/DEBUG_GCC/FV/UEFI.fd
```

`-b RELEASE` 生成发布配置。默认板级目标包含全部驱动。历史 `QEMU_FIT` 使用缩小的固件卷和 RAM 变量，无法验证完整 SPI 路径。

## 启动验收

在同一台 Linux 构建机上运行。从龙芯的 `qemu-static-20240126` 包取支持 `-M ls2k` 的可执行文件，将其绝对路径赋给 `LS2K_QEMU`。通用 `virt` 使用发行版的 `qemu-system-loongarch64`。[板级 QEMU 下载](https://github.com/LoongsonLab/2k1000-materials/releases/tag/qemu-static-20240126)

```bash
board="$edk/Build/Loongson2K1000Pkg/DEBUG_GCC/FV/UEFI.fd"
virt="$edk/Build/LoongArchVirtQemu/DEBUG_GCC/FV/QEMU_EFI.fd"
python3 "$port/scripts/test-qemu.py" ls2k "$board" --qemu "$LS2K_QEMU" \
  --check-nvram --timeout 150 --log ls2k-uart.log
"$port/scripts/test-qemu-virt.sh" "$virt" --timeout 90 --log virt-uart.log
```

测试使用临时芯片副本。通过条件是 Shell 执行串口命令并返回预期的独立输出行。跨启动测试还核对程序区、诊断扇区和芯片边界外的内容。实体板的下一份有效证据是上电前即开始采集的 `115200 8N1` 串口记录，首条标记为 `LS2K1000LA SEC: cold reset, before DDR`。

## Buildroot 启动盘

`os/buildroot/build.sh` 在 Linux 上构建 Buildroot 2025.08.1 的 musl 工具链、静态 BusyBox 和 Linux 6.12.62，再把内置 initramfs 的 EFI 内核放入 GPT/FAT 启动盘。EFI 文件路径为 `\EFI\BOOT\BOOTLOONGARCH64.EFI`。根文件系统在 RAM 中，重启会还原。模拟器通过 UART0 提供登录终端。

构建机除上文工具外，还需 Buildroot 的常用宿主依赖（make、GCC/G++、rsync、file、cpio、unzip、bc、bison、flex、wget、curl、patch、libelf 与 OpenSSL 开发头文件）、dosfstools、mtools、gdisk 和 LoongArch GNU 链接器。实测 Linux 内核使用龙芯 GCC 14.2 与 Ubuntu 的 binutils 2.46。可用 `CROSS_COMPILE`、`KERNEL_LD` 指定这两项，用 `JOBS` 控制并行数。

```bash
cd "$port"
os/buildroot/build.sh "$HOME/ls2k-os"
scripts/test-qemu.py ls2k "$board" --qemu "$LS2K_QEMU" \
  --linux-disk "$HOME/ls2k-os/ls2k-buildroot.img" --timeout 150 --log linux-uart.log
LS2K_QEMU="$LS2K_QEMU" os/buildroot/run.sh "$board" "$HOME/ls2k-os/ls2k-buildroot.img"
```

交互运行时，在 `ls2k-buildroot login:` 输入 `root`，测试系统的串口登录密码为空。执行 `uname -m`、`cat /etc/os-release`、`cat /proc/device-tree/model` 可查看来宾自身的信息。QEMU 串口模式按 Ctrl-A 后按 X 退出。自动验收还检查 `/sys/firmware/efi` 并要求来宾返回本轮随机标记。两个入口均使用临时 SPI、磁盘快照和关闭网络的虚拟机。

**旧模拟器兼容性。** 板级内核采用单核运行、软件 TLB 回填和 DMW 早期串口。20240126 模型的 `SRAI.W` 在输入高 32 位带数据时会产生错误结果，内核格式化代码对此使用等价的显式符号扩展。Buildroot 目标使用标量代码，显式关闭 LSX/LASX。实体板与当前通用 QEMU 的内核配置应单独验证。

## 中文 BIOS 设置

开机倒计时时按 **F3**。全功能固件使用 ModernSetupPkg 1.2.0 的 LVGL 界面，保留原有的 F3 启动项。方向键切换分类，回车进入所选页面，Esc 返回。首页从固件设备树、内存映射和 GOP 读取板名、CPU、内存和分辨率。教育派通过 I²C0 的 SiI9022A 读取显示器 EDID，将可用的首选时序交给文本控制台与设置首页。已在板级模型验证 640×480 至 1920×1080，无有效显示器时回退到 1024×768。[上游项目](https://github.com/MarsDoge/ModernSetupPkg)

| 页面 | 可执行的操作 |
|---|---|
| 启动 | 选择真实的 Boot####，按 N 设置一次性启动，C 清除，+ / - 调整默认顺序，回车启动。启动维护还提供文件启动、驱动和控制台设置。 |
| 高级 → 平台 | 进入教育派主频表单，查看 DDR3 训练目标、板上供电和早期串口。F10 保存前显示旧值和新值。核心电压由板上供电电路控制，表单显示其来源。 |
| 主页与高级分类 | 查看系统和设备清单、固件服务、诊断和配置目录。CPU 温度读取 2K1000LA 采样寄存器，采样溢出或越界时显示不可用。 |

![教育派模型 1280×720 中文设置首页](docs/img/setup-home-720.png)

[640×480 启动项](docs/img/setup-boot-480.png) · [主频菜单](docs/img/setup-choices-480.png) · [保存复核](docs/img/setup-review-480.png) · [复测方法与边界](docs/DDR-LAYOUT.md)

九月的串口、供电和镜像记录保留作历史线索。各版本的验证级别以本次复核记录为准。[历史时间线](docs/BRINGUP.md) · [旧版交接](docs/HANDOVER.md)

移植新增代码遵循 BSD-2-Clause-Patent。PMON 汇编与第三方组件按各自文件头和许可分发。
