# 教育派 LS2K1000LA 界面与 DDR3 冷启动复测

2026-12-12 · 2 GiB DDR3、32 位、单控制器 MC0 · 龙芯 ls2k 模型

**模拟验证通过，实板能否冷启动仍待确认。** 本次修复了小屏文字重叠、错误的 DDR 位宽选择、缺失的控制器参数、地址窗口基址和可能无限等待的训练分支。现场没有接入教育派串口或 SPI 编程器。历史 PMON 串口记录只用于对照，已删除的原厂备份没有参与测试。没有写入实体芯片。

## F3 设置界面

![1280×720 首页，由 RELEASE 帧缓冲采集](img/setup-home-720.png)

- 首页按屏幕可用空间排成上下两排共七个入口。显示和点击使用同一组坐标。640×480 保留关键值和操作入口，详细字段在系统、诊断和性能页查看。
- 启动列表把标题和路径分成两行，给右侧状态单独留宽。长路径尾部显示省略号。640×480 可同时显示三个启动项及启动维护入口。设备列表随选中项滚动，有足够宽度才显示右侧预览。
- 修正配置目录页索引越界，并增加编译期检查。表单根据实际分辨率计算行列，中文按字形宽度换行并裁剪。主题菜单和名称编辑框盖住复选框时隐藏整个控件。
- 主频菜单和 F10 确认框清除下层表单残字。复核页隔离背景，原值、新值、按钮和快捷键各占独立区域。默认焦点停在“继续编辑”。

[640×480 启动列表](img/setup-boot-480.png) · [主频下拉框](img/setup-choices-480.png) · [保存复核](img/setup-review-480.png)

| 尺寸 | 每行字节数 | 模拟显示器 | DEBUG / RELEASE |
|---|---:|---|---:|
| 640×480 | 2560 | VGA 既定时序 | 29 / 29 |
| 800×600 | 3328 | 首选详细时序 | 29 / 29 |
| 1024×768 | 4096 | EDID 校验失败后回退 | 29 / 29 |
| 1280×720 | 5120 | CTA 原生模式 | 29 / 29 |
| 1366×768 | 5632 | 宽屏详细时序 | 29 / 29 |
| 1920×1080 | 7680 | 1080p 详细时序 | 29 / 29 |

每种配置均从复位进入 F3，通过虚拟 USB 键盘采集 29 个页面或交互状态。共 348 张 PNG，按显示控制器实际步长读取，避免旧模拟器把带填充的 800 和 1366 像素宽画面显示错行。两版对应截图去除顶端 48 行和底端 36 行后，174 对中 173 对正文完全一致。VGA 诊断页的内存描述符计数分别为 61 和 65。

自动检查核对尺寸、固件及正文哈希，另查启动行间隔、五档主频、F10 两行提示、复核页遮底与焦点切换、复选框和小屏摘要。三个仍有残字的中间版本截图均被检出。另在 1024×768 下使用 USB 启动协议鼠标，点击卡片间隙未跳转，启动、USB 选中、返回主页、电源和性能入口均命中。模拟数位板未响应，鼠标验证使用的是 QEMU USB Mouse。覆盖范围为默认中文主题和上述操作。

## DDR3 排查

控制器偏移以字节计。参考[龙芯 2K1000LA 手册的表 5-11、5-12、6-5 和 12-2](https://www.loongson.cn/uploads/images/2022090113542571398.%E9%BE%99%E8%8A%AF2K1000LA%E5%A4%84%E7%90%86%E5%99%A8%E7%94%A8%E6%88%B7%E6%89%8B%E5%86%8C.pdf)、[PMON 教育派配置](https://github.com/loongson-community/pmon-ls2k1000la/blob/41760e8f600fd5cbdd3f34499b19c76e143e5380/Targets/ls2k/conf/ls2k_gypi)和板主保留的 9 月 PMON 冷启动串口记录。公开配置与这份实板记录有差别，取值以该板记录为依据。旧版指 RELEASE `a994e440…` 在同一厂商模型上的重跑结果。

| 项目 | 旧版 | 本次修订及验证 |
|---|---|---|
| 位宽 | `MC[0x1f2]=0`，训练代码选择 8 条字节通道 | 启用 `CONFIG_DDR_32BIT`，要求读回 5，选择 4 条。0x1f0 整字变为 `00080100ff050101`。 |
| 控制器表 | 100 个 64 位字，至 0x318 | 启用 `LSMC_2`，共 110 个字，至 0x368。包含 0x340 刷新调度值 `0030d40000070f01`。[PMON 参数表](https://github.com/loongson-community/pmon-ls2k1000la/blob/41760e8f600fd5cbdd3f34499b19c76e143e5380/Targets/ls2k/ls2k/loongson_mc2_param.S#L319) |
| 刷新和复位 | tRFC 为 `0x68`，0x150 为 `00020000f0020000` | 固定板级 tRFC 为 `0x4a`，0x150 为 `00000000f0020000`。使用冷启动配置，不支持 S3 恢复。 |
| 地址组织 | 0x210 至 0x228 的窗口值偏差，0x240 和 0x248 非零 | 前四个字均为 `0008010e02000006`，后两项清零。板级参数 S1 保持 `c0a18404`。 |
| 二级交叉开关 | 基址 `0x1fe00000` | 调整为 `0x1fe02000`，保留低窗。CPU 与 PCI 的 WIN3 使用基址 `0x80000000`、掩码 `0xffffffff80000000`、映射 `0xf0`。 |
| 训练失败 | 部分等待无上限，门训练重复发起请求时清零计数 | 为初始化、就绪、完成、重试增加上限。错误打印阶段和返回地址后停在 `PreMemHalt`。 |

WIN3 的 CPU 配置与 [PMON mem_win_cfg](https://github.com/loongson-community/pmon-ls2k1000la/blob/41760e8f600fd5cbdd3f34499b19c76e143e5380/Targets/ls2k/ls2k/tgt_machdep.c#L238) 对照。高窗的前 256 MiB 是低地址别名，PEI 和设备树只公布 `0x90000000–0xffffffff` 的高段。厂商模型预先映射了 RAM，因此测试还用写入监视点逐条核对固件的八次窗口写入、指令、目标和数据。实物译码仍需板上验证。

**寄存器证据。** 每次启动记录 7 组快照。旧版首次快照在可比的 100 项中有 16 项与历史 PMON 不同，另缺 10 项。新版本两种构建均有 7 × 110 项，16 个重点配置全部匹配。首组仍有 8 项差异，偏移为 `000 008 158 160 168 180 198 360`，涉及版本、DLL、补偿、初始化、突发反馈、训练状态和计数。0x360 的历史读数为 `0000010100000000`，PMON 和固件参数表均写零。保留实际读数差异。[同系列模拟器的控制器处理](https://github.com/foxsen/qemu-up/blob/56ee772cd2a26de6b6f96afc74f5084a8b9b45fe/hw/loongarch/2k1000.c#L265)

末组快照与历史 PMON 仍有 21 项差异，包含训练延时、未用通道和 0x1d0 的写延时字段。四条有效通道相对各自基址的读边沿与 ODT 相关两项（首条为 0x028、0x030）均回到 `0202000002010100`、`0000000003020202`。旧版首条为 `898a000002010100`、`ffffffff8a8a0202`。固件保留动态训练，没有写死实板测得的延时。DDR PLL 编程字为 `0x4480c000c84` 和 `0x6400001c00006`，400 MHz 是配置目标。模型读出的固定低字 `10010c87` 不能证明实际频率。

### 内存读写和故障注入

1. 进入 C 之前，对 31 个分散的非缓存 64 位地址先全部写入地址相关数据，再逐一读回，第二轮取反。范围包括低段、高段和最后一个字。正常路径打印 `DDR low/high readback OK`，随后打印 `DDR returned, entering C`。
2. 在模型里注入 CPU 与 DDR PLL 超时、初始化超时、LVL_READY / LVL_DONE 不就绪、门训练重试耗尽，以及 0x1f2 读回 0、1、3。通过改变采样结果和剩余预算测试真实失败分支。两版均按预期在交接前停机。次要显示 PLL 超时允许继续启动。
3. 第一轮写完后分别破坏 `0x00030000`、`0x90030000` 和 `0xfffffff8`，再单独破坏第二轮的 `0x90000000`。各次均报告正确的地址、期望值和实读值并停止。
4. 独立 EFI 程序 DdrCheck 读取 UEFI 内存映射，仅写入成功分配的完整 4 MiB 常规内存块。两版各覆盖低段 168 MiB、高段 1792 MiB，共 **1960 MiB**。每轮先全部写入再读回，使用互反种子与每个 64 位字的地址异或，最后释放分配。保留区、固件在用页和碎片未测。该程序随诊断介质独立提供，正常启动只运行 31 点自检。

模型能验证固件指令、错误处理和内存访问范围。实物 DDR 走线、颗粒、上电斜率、复位极性、时钟锁定和训练裕量仍待测量，现有证据不能确定此前实板不开机的唯一原因。

## 其他复测

- 两版均通过镜像结构、Shell 命令和跨两次冷启动的变量读回。程序区和诊断区保持一致。F3 取消保存、保存 900 MHz、调整和恢复 BootOrder、设置与清除 BootNext、一次性 USB 启动和恢复 1000 MHz 均通过。旧属性变量保留原属性。
- I²C0、I²C1、错误发射器 ID、EDID 校验异常、CTA 长度错误、隔行、同步越界、超频时序和无显示器均已检查。RELEASE 的独立 GOP 应用在 1366×768 和 1280×720 切换并校验末像素。温度输入未实现或溢出时报告不可用，注入有效采样时为 42 °C。模型中模拟了显示器和温度响应，未测实体 HDMI 或温度精度。
- RELEASE 在厂商 ls2k 模型直接引导 Buildroot。组合模型在 DDR 交接时比对 PC、32 个通用寄存器和 2 GiB 内存。两版在组合模型进入 Buildroot，RELEASE 另进入 Debian 安装器地区选择页、Alpine 3.25.0 和 OpenWrt 25.12.6 的 shell。
- OpenWrt 读取到内核 6.12.112、64 位 EFI、CPU 0–1、ext4 根分区。其 SPI0 驱动仍未绑定，不能据此认定板载 NOR 可用。未修改发行版内核，也未用假时钟替代设备树的真实时钟依赖。

## 构建件

固件长度均为 3,538,944 字节（`0x360000`），是 W25Q32 的程序区。**不能把它当作 4 MiB 整片备份覆盖写入。** 末尾 640 KiB 包含诊断区以及变量和容错区。两种构建在同一构建目录分别重建，逐字节比较一致。

| 文件 | SHA-256 |
|---|---|
| UEFI.fd · RELEASE | `6cafae9ff37944978ad226789e340e1a959eb4f30addfd114ee6b4674944c70e` |
| UEFI.DEBUG.fd | `b407434ed476bb03add0e62dc0fde34e967534c2d59835a64921b930836f36a6` |
| DdrCheck.efi | `9f668d33656fc8e83fe30e349e8c01a40ef8c3730fa72afa6215c7e54a04fed8` |

构建使用 EDK II `73bff006`、ModernSetupPkg `d4d98777`、LVGL `0b1ea312`，固定 `TZ=Asia/Shanghai`、`SOURCE_DATE_EPOCH=1797055733`。不同绝对构建路径会影响 PE 调试记录和 FD 哈希。两版的 DDR 调用均位于 FD 偏移 `0x2128`，指令为 `542f6c00`。发行版组合测试分别校验两版首个 1 MiB 的哈希。

## 复跑方法

先按 [README](../README.md) 准备专用 EDK II 工作区，运行准备脚本之前导出上面的两个环境变量。下列命令在已加载 EDK II 构建环境的 Bash 中执行。`port` 是板级源码目录，`edk` 是 EDK II 目录，`LS2K_QEMU` 指向 LoongsonLab qemu-static-20240126 的板级可执行文件，`media` 为 Buildroot 启动盘绝对路径。另需 dosfstools 和 mtools。

```bash
set -e
cd "$edk"
pkg=Platform/Loongson/Loongson2K1000Pkg
out=$(mktemp -d)
for t in DEBUG RELEASE
do
  build -t GCC -a LOONGARCH64 -b "$t" -n 12 -p "$pkg/Loongson2K1000Pkg.dsc"
  obj="$edk/Build/Loongson2K1000Pkg/${t}_GCC"
  cp "$obj/FV/UEFI.fd" "$out/UEFI.$t.fd"
  cp "$obj/LOONGARCH64/SecMain.debug" "$out/SecMain.$t.debug"
done
build -t GCC -a LOONGARCH64 -b RELEASE -D LS2K_DDR_TEST=TRUE \
  -p "$pkg/Loongson2K1000Pkg.dsc" -m "$pkg/Tests/DdrCheck/DdrCheck.inf"
disk="$out/ddr-check.img"
truncate -s 16M "$disk"
mkfs.fat -F 16 -n DDRCHECK "$disk"
mmd -i "$disk" ::/EFI ::/EFI/BOOT
mcopy -i "$disk" "$obj/LOONGARCH64/DdrCheck.efi" ::/EFI/BOOT/BOOTLOONGARCH64.EFI

cd "$port"
for t in DEBUG RELEASE
do
  fd="$out/UEFI.$t.fd"
  python3 tools/check_board_image.py "$fd"
  python3 scripts/test-premem.py --ddr --firmware "$fd" --qemu "$LS2K_QEMU" \
    --symbols "$out/SecMain.$t.debug" --objdump "${GCC_LOONGARCH64_PREFIX}objdump" \
    --output "$out/premem-$t"
  python3 scripts/test-qemu.py ls2k "$fd" --qemu "$LS2K_QEMU" \
    --ddr-disk "$disk" --log "$out/memory-$t.log" --timeout 240
  python3 scripts/test-qemu.py ls2k "$fd" --qemu "$LS2K_QEMU" \
    --check-nvram --log "$out/nvram-$t.log" --timeout 230
  for mode in vga small checksum cta wide 1080p
  do
    python3 scripts/test-monitor-modes.py --qemu "$LS2K_QEMU" --firmware "$fd" \
      --case "$mode" --setup-media "$media" --output "$out/screens/$t/$mode"
  done
  python3 scripts/test-setup-layout.py --firmware "$fd" "$out/screens/$t/"*
done
```

历史对照另用 `python3 tools/compare_ddr_logs.py pmon-mc.log previous-mc.log "$out/premem-RELEASE/map-uart.log" comparison.csv`。工具仅提取前七组连续控制器寄存器，旧版缺失的偏移留空。历史串口日志中的八字内存探测不会被算作控制器快照。发行版组合环境见[引导验证](DISTRO-BOOT.md)，显示和 I²C 模型细节见[前一轮移植记录](MODERN-SETUP.md)。
