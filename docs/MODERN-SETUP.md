# 教育派图形设置与冷启动复核

**新版入口**　同日后续的[界面与 DDR3 冷启动复测](DDR-LAYOUT.md)包含新的固件哈希、六种分辨率的操作截图、内存诊断和故障注入。下文保留早期版本的结果。

2026-12-12 在 MS-A2 上交叉编译 LoongArch64 EDK II，分别用厂商 ls2k 模型和通用 virt 模型验证。教育派实物目前没有接入串口或 SPI 编程器。已删除的原厂 W25Q32 读件未参与本次试验。

九月 ZCode 记录《龙芯LS2K1000LA移植OpenWrt调研》明确提出从复位开始运行 EDK II、HDMI 中文设置、按分辨率布局、列出真实启动项和可保存的 CPU 主频。本次还用官方 OpenWrt 磁盘、Buildroot 启动盘和两份发行版安装介质验收固件引导。

## 上一轮教育派显示与温度复测

MS-A2 交叉编译的板级 RELEASE 为 `a994e4407c760db4118632890d2189a51c774c38e60275c592280dd4b8e90286`，DEBUG 为 `010783f5fc310fd7f1f1880d898062f4476b34cc049b0d9f1cfe16428defc5fb`。两者均为 0x360000 字节的 W25Q32 **程序区**。本节记录这两个版本。后文保留原有版本的哈希和复核历史。

从复位启动时，驱动先识别 SiI9022A，经 DDC 读取显示器 EDID。它检查头部、校验和、同步方式、有效区域、消隐和像素时钟，解析基本块的详细时序、三种常用既定时序和第一块 CTA 扩展中的详细时序及常用高清模式。板级上限为 1920×1080，发射器为 25–165 MHz。驱动只公布能生成时钟的逐行模式。时序无效、无显示器或 DDC 授权超时时使用原来的 PMON 1024×768。固件通过 HDMI 接口发送 DVI 兼容 RGB 视频。[2K1000LA 手册，第 30 章](https://www.loongson.cn/uploads/images/2022090113542571398.%E9%BE%99%E8%8A%AF2K1000LA%E5%A4%84%E7%90%86%E5%99%A8%E7%94%A8%E6%88%B7%E6%89%8B%E5%86%8C.pdf) · [SiI9022A 输入时钟规格](https://media.digikey.com/pdf/Data%20Sheets/Lattice%20PDFs/SiI9022A%2C24A_Aug-2016.pdf#page=19) · [Linux 的 SiI902x DDC 总线交接](https://github.com/torvalds/linux/blob/v6.12/drivers/gpu/drm/bridge/sii902x.c)

| F3 实测尺寸 | 时序来源与观测 |
|---|---|
| 640×480 | 基本块只声明 VGA 60 Hz。中文主页和底部按键栏均可见。 |
| 800×600 | 详细时序，步长 3328 字节。固件同时公布 1280×720，启动和 F3 均保持显示器的首选模式。 |
| 1024×768 | 无发射器、发射器 ID 错误、DDC 未授权、已授权但显示器无响应、校验和错误、172.8 MHz、隔行、同步脉冲越界和 CTA 长度错误，均回退。 |
| 1280×720 | I²C1 参考接法，基本块的首选时钟超过上限。第一块 CTA 扩展将 720p 标为原生，另支持 1080p。DEBUG 和 RELEASE 在 F3 前后均保持 720p。 |
| 1366×768 | I²C0，详细时序指定正行同步、负场同步，步长 5632 字节。控制器寄存器逐项读回。 |
| 1920×1080 | I²C0，60 Hz、目标像素时钟 148.50 MHz。原厂模拟器 F3 截图与来宾帧缓冲的 14504 个采样点全部相符。 |

2024-01-26 厂商模型缺少 SiI9022A 和显示器 EEPROM。测试在私有虚拟机中使用模型现有 I²C 从设备应答地址，通过调试接口为控制器的接收寄存器提供授权位和 EDID 字节。固件自行执行地址、偏移、重复 START、逐字节读取、末字节 NACK 和 STOP。测试还独立读取 DC 和发射器设置。该模型在可见行宽不是 256 字节整数倍时按紧密排列显示。800×600 的 3410 个采样点和 1366×768 的 7350 个采样点都复现了这一行为，这两张预览从来宾帧缓冲按实际 DC 步长解码。原始模拟器截图也保存在验证目录。[同系列 QEMU 显示代码](https://github.com/foxsen/qemu-up/blob/56ee772cd2a26de6b6f96afc74f5084a8b9b45fe/hw/display/ls_fb.c#L160-L171)

独立 USB 应用在 RELEASE 上通过 PCI 设备 0:6:0 的 GOP 查询模式，在 1366×768 与 1280×720 之间切换，验证清屏、最后一个像素、视频区复制和越界返回，随后恢复 1366×768。教育派设置的温度来自 `0x1fe01510`，只读采样寄存器。原厂模型读零时显示不可用。单独模拟有效 ADC 值时应用报告 42 °C，相同数值加溢出位后报告不可用。实物测温精度仍需板上对照。[2K1000LA 手册，第 8 章](https://www.loongson.cn/uploads/images/2022090113542571398.%E9%BE%99%E8%8A%AF2K1000LA%E5%A4%84%E7%90%86%E5%99%A8%E7%94%A8%E6%89%8B%E5%86%8C.pdf) · [Linux LS2K1000 温度驱动](https://github.com/torvalds/linux/blob/v6.12/drivers/thermal/loongson2_thermal.c)

同一 RELEASE 在厂商模型从 USB 登录 Buildroot。组合模型分别到达 Buildroot 和 Alpine root shell、Debian 安装器的地区选择页。三次交接均比对 PC、32 个通用寄存器和 2 GiB RAM。DEBUG 和 RELEASE 均冷启动两次验证 NVRAM，程序区和诊断区逐字节相符。F3 的取消、保存、启动顺序、BootNext 和恢复默认 1000 MHz 已复测。实物断电启动、DDR 训练和 HDMI 锁定仍待观察。

本次 F3 画面。[1920×1080 模拟器截图](img/monitor-1920x1080.png) · [800×600 帧缓冲预览](img/monitor-800x600.png)

**复跑板级显示测试**

```bash
out="$HOME/loongson-review/verified/monitor-modes"
q="$HOME/loongson-review/deps/qemu-20240126/qemu/bin/qemu-system-loongarch64"
cd "$HOME/loongson-review/edk2-loongson2k1000"
python3 scripts/test-monitor-modes.py --firmware "$out/UEFI.DEBUG.fd" --qemu "$q" \
  --case small --output "$PWD/result-small"
python3 scripts/test-monitor-modes.py --firmware "$out/UEFI.fd" --qemu "$q" \
  --case cta --bus 1 --output "$PWD/result-720p"
python3 scripts/test-monitor-modes.py --firmware "$out/UEFI.fd" --qemu "$q" \
  --case wide --probe-media "$out/probe/gop-check.img" --output "$PWD/result-gop"
```

`--output` 使用新目录，以便保存每次的 EDID、串口、寄存器读回和截图。USB 应用可在已准备好的 EDK II 工作区用 `build -a LOONGARCH64 -t GCC -b DEBUG -D LS2K_GOP_TEST=TRUE -p Platform/Loongson/Loongson2K1000Pkg/Loongson2K1000Pkg.dsc -m Platform/Loongson/Loongson2K1000Pkg/Tests/GopCheck/GopCheck.inf` 生成。将 `GopCheck.efi` 放到 FAT 介质的 `\EFI\BOOT\BOOTLOONGARCH64.EFI`。

板级构建共用 `Loongson2K1000Pkg.fdf.inc` 中的 `BOARD_MIN` 默认值。已移除 DSC 在 `[Defines]` 外重复声明该默认值的代码，DEBUG 和 RELEASE 重新编译后，都与各自模拟验证件逐字节一致。显式指定 `-D BOARD_MIN=TRUE` 的精简 RELEASE 也启动到了可交互的 Shell。前端构建时间使用 `SOURCE_DATE_EPOCH=1797013759`。在原工作区和输出目录清空重建时，RELEASE 哈希一致。更换输出目录时，SEC、DXE Core 和设置应用的 PE 调试记录含有不同的绝对路径，整份 FD 的哈希也随之改变。

## OpenWrt 原版 EFI 启动

九月规划中的 OpenWrt 已补测。在 MS-A2 的板级组合模型中，RELEASE 从 USB 加载 OpenWrt 25.12.6 官方 EFI 磁盘的 GRUB。默认菜单自动加载原盘内核和 ext4 根分区。串口进入 root shell 后，`uname -rm` 返回 `6.12.112 loongarch64`，EFI 位宽为 64，设备树为 `Loongson-2K1000LA Education Board`，在线 CPU 为 `0-1`，根挂载为 `ext4`。`ubus call system board` 返回的目标为 `loongarch64/generic`。QEMU 将磁盘写入放在临时快照内。压缩下载件的 SHA-256 为 `c19891f0c04073c5e1f8481a774e1589ef157801f943444b13d8665933c4ea0d`，解压后的原盘为 `72d6b9513db3bc6f59d27803172075a3965b2dc263063c607868b6f9eddcecc1`。[OpenWrt 官方发布目录](https://downloads.openwrt.org/releases/25.12.6/targets/loongarch64/generic/)

来宾能从 USB 根分区运行。板载 SPI0 在 Linux 中没有绑定驱动，延长观察后内核记录 `1fff0220.spi: deferred probe pending`。这个 SPI 节点在教育派设备树中引用 SoC 的启动时钟，OpenWrt 此版本的通用内核配置关闭了该时钟驱动。这里的运行结果限于组合模型，实体板的 NOR 读写、网口及 HDMI 仍待板上验证。[OpenWrt 25.12.6 内核配置](https://github.com/openwrt/openwrt/blob/v25.12.6/target/linux/loongarch64/config-6.12#L127)

在同一台 MS-A2 上，四次发行版测试均从已核对的复位窗口执行，DDR 交接逐次比对 PC、32 个通用寄存器和 2 GiB RAM。Buildroot、Alpine 和 OpenWrt 进入了 shell，Debian 安装器到达地区选择页。

[复跑 OpenWrt 与查看介质版本](DISTRO-BOOT.md#openwrt-25126)

## 初版图形界面

上游 ModernSetupPkg 1.2.0 固定在 `d4d987777e3e1d74f1ab25612ac14406c2b58790`，LVGL 固定在 `0b1ea312de6287984db9ed46ddc1291fbecc7895`。固件包含 ModernSetupApp、ModernDisplayEngineDxe 和常驻的 ModernBootMaintenanceDxe。表单读写使用 EDK II 原生 FormBrowser 与上游保存审阅扩展。最小板级配置保留文本浏览器。[ModernSetupPkg](https://github.com/MarsDoge/ModernSetupPkg) · [LVGL 固定版本](https://github.com/lvgl/lvgl/commit/0b1ea312de6287984db9ed46ddc1291fbecc7895)

显示、输入、主题、启动维护和上游数据查询库随前端一起移植。首页在无 SMBIOS 时读取设备树，显示教育派板名与 `loongson,la264`。布局随 GOP 大小调整。早期教育派驱动发布单一的 1024×768 模式，固件对实际 HDMI 发射器和显示器的时序兼容性尚待实物测量。首页铜色 PCB 背景是本项目用 ImageGen 生成的示意纹理。截图取自模拟器显示输出。字体包含上游 Noto Sans CJK 子集和板级页面新增字形。[字体许可与第三方说明](https://github.com/MarsDoge/ModernSetupPkg/blob/d4d987777e3e1d74f1ab25612ac14406c2b58790/THIRD_PARTY_NOTICES.md)

平台语言和原生表单共用 UEFI 的 PlatformLang，ISO 和 RFC 语言表按同一顺序配对。原生表单缺少译文时可回退到英语。FAT 驱动为文件名匹配保留固件中可用的英语排序协议，中文系统也能挂载 USB 上的 EFI 文件系统。

| 模拟器截图 | 实际操作 |
|---|---|
| [首页](img/modern-setup-home.png) | F3 进入设置。板型和 CPU 来自设备树，2032 MiB 来自固件内存视图。 |
| [启动顺序](img/modern-setup-boot.png) | 调整后读回 BootOrder，用 N 和 C 设置、清除 BootNext。图中 USB 项已选为下次启动设备。 |
| [主频设置](img/modern-setup-clock.png) · [保存审阅](img/modern-setup-review.png) | F10 显示 1000 → 900 MHz。取消后在全新变量区读不到新值，确认后可跨冷启动读回。 |

## 从复位到启动设备

| 路径 | 修订与可观察现象 |
|---|---|
| SEC 与 UART | 设置 GENCFG1 的串口模式并保留其它位，UART0 / UART3 输出冷复位标记。必要 PLL 和 DDR 初始化等待均有上限。失败在使用 DDR 栈前输出诊断并停下。像素时钟失败可交给 DXE 重试。 |
| DDR 训练 | 修正训练成功后落入失败提示的分支，以及一次重试耗尽后继续执行的问题。模型中的训练结束标记与实体 DDR 电气裕量需要分别判断。 |
| 显示控制器 | 先设置帧缓冲地址、步长和时序，再启用扫描。优先请求 DC DMA 一致性，寄存器未接受该设置时改用不可缓存的保留页。厂商模型走后者，串口记录为 `scanout uncached`。 |
| 主频与恢复设置 | 等变量服务可用后读取保存值。F3 和内部 Shell 保持 SEC 的 1000 MHz 配置。外部启动前仅对本次复位时已保存且仍有效的非默认值重配 PLL。标准启动选项无效时维持 SEC 设置。 |
| 持久化 | 原生表单从 ConfigAccess 读取真实默认值和现有设置，保存前显示具体差异。旧设置变量的 NV / BS 属性、新变量的 NV / BS / RT 属性均可由驱动处理。启动超时绑定标准 Timeout 变量。 |

### 教育派 HDMI 接线

龙芯规范图 2-9 中，教育派用 DVO0 连接 SiI9022，控制总线为硬件 I²C0。相邻的龙芯派 PAI_UDB_V1.5 示例把 HDMI 放在 DVO1，经 I²C1 配置。旧驱动只探测 I²C1，并且要求两路像素时钟同时锁定。修订后先在 I²C0（0x1fe21000）探测 0x39，成功后仅启用 DVO0；同时保留 I²C1（0x1fe21800）参考接法和两路时钟各自的锁定检查。识别依据是 TPI 设备号 0xB0，另记录两字节修订号。[龙芯统一系统架构规范，第 79 页](https://www.loongson.cn/uploads/images/2023112408484434941.%E9%BE%99%E8%8A%AFCPU%E7%BB%9F%E4%B8%80%E7%B3%BB%E7%BB%9F%E6%9E%B6%E6%9E%84%E8%A7%84%E8%8C%83%EF%BC%88LA%E6%9E%B6%E6%9E%84%E5%B5%8C%E5%85%A5%E5%BC%8F%E7%B3%BB%E5%88%97%EF%BC%89V1.0.pdf#page=79) · [Linux SiI902x 驱动](https://github.com/torvalds/linux/blob/v6.12/drivers/gpu/drm/bridge/sii902x.c)

初版 I²C 测试让当时的板级 DEBUG 固件从复位执行。它在单独的虚拟机中，用 DS1338 的可写寄存器替代 0x39 处的芯片寄存器，保留厂商模型的 MMIO 和 I²C 控制器。两路接法分别识别到 B0/09/01，寄存器 0x1E 从 A3 变为 A0，0x1A 从 18 变为 08。错误设备号 0x41 保留这两个寄存器的原值。三次均发布 1024×768 GOP。试验覆盖总线选择、读改写和驱动回退；HDMI 发射器的电气时序及显示器锁定仍待实测。

使用 LoongsonLab 的 2024-01-26 模型。单独的超时试验在实际 RELEASE 指令读取状态后，把返回状态设为未就绪并置为最后一次轮询，由原分支走入诊断。对 CPU PLL 和 DDR，串口分别报告 `PLL lock timeout @ 1fe00480` 和 `DDR init timeout`，随后进入 PreMemHalt。对未引出的 DVO1 像素时钟，在 0x1fe004c0 注入同样的超时后，串口报告 DDR 已返回，BSP 进入 SecCoreStartupWithStack。[硬件寄存器手册](https://www.loongson.cn/uploads/images/2022090113542571398.%E9%BE%99%E8%8A%AF2K1000LA%E5%A4%84%E7%90%86%E5%99%A8%E7%94%A8%E6%88%B7%E6%89%8B%E5%86%8C.pdf) · [厂商模型](https://github.com/LoongsonLab/2k1000-materials/releases/tag/qemu-static-20240126)

## 验证件与启动结果

本节的初版 RELEASE 与 DEBUG 均为 W25Q32 的 0x360000 字节程序区。板级 RELEASE 在单独清空构建输出后用同一编译器重建，与下表验证件逐字节一致。重建时用 SOURCE_DATE_EPOCH=1797013759 复现前端版本时间。独立解析检查了 0x2000 的 LoongArch64 SEC、首卷内的 SPI PEIM，以及第二卷中实际解压出的 LoongArch64 PE32+ DXE Core。

| 文件 | SHA-256 |
|---|---|
| 板级 RELEASE，UEFI.fd | `0441723bf415b0ebeeae21fe185d9f243245323185b29e61b354975266d6e99e` |
| 板级 DEBUG，UEFI.DEBUG.fd | `38d1261712413d377636e5b002da1d86f5542dea9bbda562cd5388984fa93642` |
| Buildroot 2025.08.1 USB 镜像 | `a5fdb8c429134c169ba13222b6a6175573cd9235d0f5f4a42519f77f83216302` |

| 环境 | 已观察到的结果 |
|---|---|
| 厂商 ls2k，板级 DEBUG 与 RELEASE | Shell 执行命令。用同一私有 SPI 副本冷启动后，变量仍可读，程序区和诊断扇区逐字节一致。 |
| 厂商 ls2k，F3 与 USB | DEBUG 固件读取保存的 900 MHz，同时保留恢复频率。USB BootNext 被消费，固件申请 900 MHz，进入 Buildroot 并返回板名。再次在 F3 保存 1000 MHz，新进程读回默认值。旧 NV/BS 属性的变量也能保存，属性值仍为 3。RELEASE 自动引导同一 USB 盘并进入 Linux 6.12.62。 |
| 组合模型，板级 RELEASE | Debian 14 forky 的原版 loong64 安装器从语言选择进入地区选择。Alpine 3.25.0 的原版 loongarch64 介质进入 root shell，返回 EFI 位宽 64、教育派板名和在线 CPU 0–1。两次 DDR 交接均比对 PC、32 个通用寄存器和 2 GiB RAM。 |
| 通用 virt，DEBUG 与 RELEASE | 两个构建分别用配套变量模板启动到可交互 Shell。另一次在 1280×800 模式打开图形首页。 |

### 两条启动告警的复测

复测使用上表的板级 RELEASE。新建的 Buildroot USB 盘 SHA-256 为 `34345fc5822a22f8d11890d085c1849769633938d01bc5bbe5c5c2c3dbda2dab`。Debian 和 Alpine 继续使用原版只读 ISO。

**像素分频器。** 2K1000LA 手册表 5-16、5-18 指定 PIX0 和 PIX1 各占一个寄存器的低六位，地址分别为 `0x1fe004b8` 和 `0x1fe004c8`。在 2024-01-26 厂商模型上，逐条执行 RELEASE 的两条 SEC 存储指令，实际写入值均为 20。两次写入后立即按 32 位、64 位读回都为零。厂商日志还记录 DXE 对两址各写入 26，四次写入均命中未映射地址。暂停虚拟机后进行独立读写，RAM 对照能保存测试值。Linux 6.12.62 另有一处地址错误，两个时钟原来都读基址加 `0x38`。修订后的 Buildroot 内核为 PIX1 使用 `0x48`，厂商日志实测两次读取已分别落到手册指定地址。[龙芯寄存器手册](https://www.loongson.cn/uploads/images/2022090113542571398.%E9%BE%99%E8%8A%AF2K1000LA%E5%A4%84%E7%90%86%E5%99%A8%E7%94%A8%E6%88%B7%E6%89%8B%E5%86%8C.pdf#page=68) · [Linux 6.12.62 时钟驱动](https://github.com/gregkh/linux/blob/v6.12.62/drivers/clk/clk-loongson2.c#L156-L157)

组合模型现保存这两个六位字段。复位读值为 0、0。同一固件到达 DDR 调用前读值为 20、20。分别写一路后读得 19、20 和 19、24，再复位回到 0、0。修订后的 USB 盘在原厂模型和组合模型均进入 Buildroot。原厂模型仍打印两条分频告警。组合模型的 root shell 从两个物理地址分别读到 `0x14`，内核日志中两条告警均消失。该实验覆盖寄存器访问，实际像素时钟频率和显示器锁定仍待板上测量。

**CPU 探测。** Debian 7.3.8-1 的告警定位在 `cpu-probe.c:251`。内核用 PRCFG1 报告的保存寄存器数量生成位掩码。旧组合模型双核的 `csrrd 0x21` 均返回零，导致计算出现移位 64。独立来宾程序逐项写入、读回 SAVE0 至 SAVE7，两核都通过。组合模型按上游 LA464 的实现将 SAVE_NUM 设为 8。两个模拟核均读回 8。用旧 CPU 模型复测时，验收程序会捕获原告警。修订后 Debian 进入地区选择页，Alpine 进入 root shell，两份串口日志均未出现 UBSAN。三种系统的 DDR 交接逐次比对 PC、32 个通用寄存器和整段 2 GiB RAM。[Debian 对应版本源码](https://sources.debian.org/src/linux/7.3.8-1/arch/loongarch/kernel/cpu-probe.c/#L251) · [上游 QEMU LA464 配置](https://github.com/qemu/qemu/blob/v9.1.0/target/loongarch/cpu.c#L459-L465)

教育派实物的断电启动、DDR 训练裕量、HDMI 和安装后从目标盘启动仍待串口或现场观察。

## 复跑

镜像检查、Shell、变量持久化与 Buildroot 的命令见 README。超时试验使用同一次 RELEASE 构建的 ELF 和实际 FD，产生日志的目录应为新目录。

```sh
board="$edk/Build/Loongson2K1000Pkg"
python3 scripts/test-display-i2c.py --firmware "$board/DEBUG_GCC/FV/UEFI.fd" \
  --qemu "$LS2K_QEMU" --output display-result
python3 scripts/test-premem.py --firmware "$board/RELEASE_GCC/FV/UEFI.fd" \
  --symbols "$board/RELEASE_GCC/LOONGARCH64/SecMain.debug" \
  --qemu "$LS2K_QEMU" --output premem-result
```

发行版试验沿用基线 ISO 和同一套双进程夹具。脚本检查完整板级镜像结构，按复位窗口的 SHA-256 选择 DDR 交接位置，记录整份镜像的 SHA-256，每次重新核对通用寄存器、PC 和完整 2 GiB RAM。Buildroot 在厂商模型和组合模型中均启动到 root shell。Debian 与 Alpine 用户空间测试使用提供 LSX 的组合 CPU 模型。[夹具与复跑命令](DISTRO-BOOT.md)
