# LS2K1000LA 教育派 EDK II 移植：问题与分析总录

> 以下为 2026 年 9 月的历史记录。板主反馈此前发布镜像均未在其板上正常开机。 当前版本、模拟器及实机状态见[本次复核](REVIEW.md)。

> 状态截至 2026-09-16：**v7 真机验证通过启动**（良好供电下正常进 Boot），HDMI 黑屏
> 根因已实锤（P5，待 v8 上机）；**QEMU `ls2k` 机器上跑通完整固件，到达 `Shell>`**
> ——闭合测试期间又挖出 3 个 BDS/Shell 缺陷（P6–P8），其中 P7 同样会让真机的
> Shell 无法启动。
> 按时间线的版本记录见 [BRINGUP.md](BRINGUP.md)；本文按"问题"组织，便于从故障现象反查根因与修法。
> **进行中的 QEMU 8.2 移植与外设建模**见 [QEMU-PORT.md](QEMU-PORT.md)；
> **接手入口**见 [HANDOVER.md](HANDOVER.md)。

---

## 1. 项目概况

| 项 | 内容 |
|---|---|
| 目标 | 全量 EDK II（UEFI）移植到龙芯 2K1000LA 教育派，替换原厂 PMON |
| 构建 | GitHub Actions（增量缓存，~1.5 min/轮），双目标：真机 `Loongson2K1000Pkg` + QEMU 回归 `OvmfPkg/LoongArchVirt` |
| QEMU 侧已验证 | 图形 BIOS、中文 LVGL 设置中心（超频/启动/PMON 参数页）、OpenWrt 24.10 启动 |
| QEMU `ls2k` 闭环烟测 | 用本仓库固件 + `qemu-system-loongarch64 -M ls2k` 跑完整 DXE/BDS，**已到 `Shell>`**；期间修掉 P6–P8 |
| 真机侧现状 | v1–v6 无输出/复位循环（根因见 P1–P4）→ **v7 启动正常**；v8 起 HDMI 修复待验证；**v9–v13 上机全部整机静默**（蜂鸣/串口/HDMI 皆无、flash 无痕迹），根因候选与最新一轮修复见 [BRINGUP.md](BRINGUP.md) v13/v16 节与 `docs/understanding/08..10` |
| 闪存 | W25Q32 4MB：FV `0x0–0x360000`、进度日志 `0x360000–0x36F000`、标记扇区 `0x36F000–0x370000`、变量区 `0x370000–0x3B0000`、FTW 工作 `0x3B0000–0x3C0000`、FTW 备用 `0x3C0000–0x400000`（**唯一地址表见 [BOOTLOG.md](BOOTLOG.md) §2 与 `fdf.inc:79-113`**）|
| 调试通道 | RS232 调试口（59/60）为唯一出厂输出；LVTTL 需固件开引脚复用（v7 起） |

---

## 2. 问题清单（按发现顺序）

### P1 真机串口零输出（v1–v4）

**现象**：QEMU 一切正常；刷入真机后 RS232（59/60）一个字节都没有，HDMI 黑屏。
读取链路已排除嫌疑：STM32 桥 32KB 连续流零丢失；59 脚 −5.14V（mark 空闲）说明接线正确。

**根因是三层叠加**，逐版剥开：

| 层 | 根因 | 修复 | 版本 |
|---|---|---|---|
| ① | `SerialPortLib` 用 OvmfPkg 的 FDT 版 16550 库；真机无 FDT 时 `GetSerialRegisterBase()` **返回 0 不回退**，全部 `DEBUG()` 写地址 0 | 换成原生 `Loongson2KSerialPortLib`（直连 `0x1fe20000`，不依赖 FDT/KS1） | v2 |
| ② | `PreMemInit()` **先初始化 UART 打 banner、后配 APB BAR**；调试串口挂在 APB BAR 之后，banner 写进未路由地址全丢（逆向出厂 PMON 发现其顺序为 SPI→APB BAR→看门狗→UART） | 对齐 PMON 顺序 | v3 |
| ③ | SPI 读时钟分频写了源码默认值 `0x17`，出厂二进制实际为 `0x27` | 对齐 `0x27` | v3 |

**方法论**：capstone 6.0.0a9 逆向出厂 PMON，指令编码全部用真实字节交叉校准；
提取出厂内嵌 DTB 与我们的逐项对比。逆向同时确认以下**一致无需改**：UART 寄存器序列
（分频 54→68、8N1、FCR=0x47）、内存映射（0x200000+0xee00000 / 0x90000000+0x70000000）、
`watchdog_close`、APB BAR 配置代码。

### P2 复位循环：复位灯闪烁/常亮（v5–v6）

**现象**：v5 起复位灯持续闪烁，v6 变常亮；HDMI 黑、串口无声。

**根因 A（结构性）**：SEC 在 `CRMD=0xb0`（分页开、无自有页表）下运行——写完 CRMD 后的第一条
取指即走 TLB → 异常 → `EBASE` 未设 → 跳飞 → 外部看门狗复位。**「真机启动 ROM 只把 NOR 前 256KB
拷入片上 SRAM」是错的**（2026-09-19 更正：手册无此划分；见 [BRINGUP.md](BRINGUP.md) v6 节与
10 号对抗复核 §2、§7.2）。下面那张 FFS 表证明的只是「这些对象在低 1 MB 之外」：

| 访问对象 | 位置 | 结果 |
|---|---|---|
| SEC / PEI_CORE | ≤0x2A074 | 256KB 内 ✓ |
| 压缩 DXEFV | 0x467E0–0x154396（≈288KB 起） | ✗ |
| DTB 拷贝目的 / PEI 临时栈 | 低地址 DRAM | ✗ 无映射 |

第一次越界访问 → TLB 异常 → EBASE 未设 → 跳垃圾地址 → 外部看门狗复位 → 循环。
QEMU 无此问题的原因：其加载器映射整个地址空间。
**（2026-09-19 删除该旁证）**：PMON 拷进锁定缓存的是数据段，控制流跳的是 flash 的 cached 别名
（09 号对抗复核 §2.2），所以「原厂引导从不依赖 256KB 之外的取指映射」不成立；
v5→v6 的复位循环只用 `CRMD` 的 DA/PG 就能完全解释。

**修复**：`CRMD 0xb0 → 0xb8`（DA=1 直接寻址优先于 PG），SEC 全阶段直接物理访问；
后续阶段照常建页表。已反汇编核实编入（v6）。

**根因 B（v5 引入）**：四路串口输出中的 UART4/5（53/54、55/56）默认**未复用**（见 P3），
对未挂时钟的控制器做 MMIO 加剧了不稳定。v6 收敛为 UART0+UART3。

### P3 LVTTL 引脚无输出（贯穿全程，v7 定论)

**现象/疑问**：TTL 串口（8/10、53/54、55/56）始终没有调试输出；板卡手册 8/10 两行
都印 `UART3_TXD`（笔误）。

**数据手册（2K1000LA 处理器用户手册）证据链**：

1. 表 15-1：UART 基址 = BAR + (UART 号 << 8)，BAR=0x1fe20000 → UART0/3/4/5 =
   0x1fe20000/300/400/500；
2. **寄存器 `0x1FE00428`（通用配置 1，手册 §5.2 / 表 5-3，印刷 p.36-37）`uart0_enable[3:0]`
   缺省 `0x1 = 4'b0001 = "8 线模式（仅 uart0）"`**；`4'b0011` = 4 线模式（uart0+uart3）；
   `4'b1111` = 2 线模式（uart0+uart3+uart4+uart5）；同表的 bit7:4 = `uart1_enable`、bit11:8 = `uart2_enable`、
   bit12 = `uart1_sel`、bit13 = `uart2_sel`。**`0x1FE00420`（通用配置 0，表 5-2）里没有 uart0_enable**：
   它的 bit0-3 是 `gmac_coherence_en`/`gmac0,1_sdb_flowctrl`/`gmac1_sel`，bit4 `hda_sel`、bit6 `i2s_sel`、
   bit7 `lio_sel`、bit8 `sata_sel`（2026-09-19 更正）；
3. 出厂 PMON 二进制实际写的是 `0x1FE00420 |= 0x3fd19`（我反汇编出厂镜像 `0x1c0015f4-0x1c001610` 核实：
   `0x800000001FE00420 |= 0x3FD19`；源码注释值 `0x1f49` 与二进制不符）——按表 5-2，它打开的是
   gmac/hda/i2s/lio/sata 等**选择位**，**与 uart0_enable / UART3 引脚无关**。
   所以「出厂 PMON 打开了 uart5 引脚」这个推断要撤回；`0x3fd19` 只能当作「PMON 原样、别乱动 0x420」的证据。

**结论**：**出厂状态下没有任何 LVTTL 脚输出调试信息**；唯一输出是 UART0 → 板载 RS232
收发器 → 59/60 脚。缺 M.2 硬盘**不会**导致复位（PMON 无此逻辑；蜂鸣点也在存储枚举之前）。

**修复**（v7）：`UartPinMuxInit()` 在 APB BAR 之后、串口初始化之前，读改写 `0x1fe00420`
（逐字节照抄 PMON 的 `0x3fd19`）。**但按手册表 5-3，这个写不会接通 UART3**——`uart0_enable`
在 `0x1FE00428`。本轮据此在 `0x1FE00428[3:0]` 补写 `0xF`（读改写，出厂运行态值），并保留 `0x420`
的原有写入（见 [BRINGUP.md](BRINGUP.md) v16 节三）。

### P4 供电不足（真正的第一因，最后确认）

**现象转折点**：把**原厂 PMON 完整烧回**后，板子同样复位循环，且蜂鸣器连续"滴滴滴"。

**分析**：PMON 每次开机只在 `locate:` 处响**一声**（`beep_on`→延时→`beep_off`，GPIO39），
位置在关看门狗之后、DDR/PLL 初始化之前。连续蜂鸣 = 反复重启，且每次都死在蜂鸣之后、
恰是**DDR/PLL 拉电流的瞬间**。出厂固件也如此 → 问题不在固件 → 指向供电。
板卡手册要求 **5V≥2A Type-C 且需快充线**；实际供电不足 → 电流尖峰掉压 → 复位循环。

**用户已实测确认：换合格供电后问题消失。** 这也解释了 v1–v6 所有"无输出"为何
连对照实验都做不成——**板子可能从未在良好供电下启动过任何固件**。

**教训（记录在案）**：今后任何"刷完没反应"，先用原厂固件做对照，并第一时间核对
供电规格；固件侧排除法应在确认基础设施（供电/时钟/复位）正常之后进行。

### P5 HDMI 黑屏（v7，根因已实锤）

**现象**：v7 在良好供电下烧入后，机器确实启动（上电闪一下、进入 Boot），
但 HDMI 始终黑屏——**显示链路全程没有点亮**。

**定位方法**：全代码审查 + 对出厂 PMON 备份二进制做定向反汇编
（capstone 6.0.0；注意其对 `lu52i.d` 有解码缺陷，自动扫描会静默中断，关键指令需手工解码）。

**铁证**（出厂备份 `W25Q32_dump_20260915_115813.bin`，文件偏移 0x15e4 起）：

```
0x15e0: ld.w    $a2, $t0, 0        ; 读 [0x1fe00430]
0x15e4: lu12i.w $t1, 0x30          ; t1 = 0x30000
0x15e8: ori     $t1, $t1, 0x12     ; t1 = 0x30012
0x15ec: or      $a2, $a2, $t1      ; a2 |= 0x30012
0x15f0: st.w    $a2, $t0, 0        ; 写回 0x1fe00430 ← pcie0/1 + DVO0/DVO1 引脚输出使能
0x15f4: lu12i.w $t0, 0x1fe00
0x15f8: ori     $t0, $t0, 0x420
0x15fc: lu52i.d $t0, $t0, 0x800    ; t0 = 0x800000001fe00420
0x1600: ld.w    $a2, $t0, 0        ; 读 [0x1fe00420]
0x1604: lu12i.w $t1, 0x3f
0x1608: ori     $t1, $t1, 0xd19    ; t1 = 0x3fd19
0x160c: or      $a2, $a2, $t1
0x1610: st.w    $a2, $t0, 0        ; 写回 0x1fe00420 ← i2c0/i2c1 等外设使能
```

**根因**：`LoongsonPreMem.c` 里唯一携带这两处完整写入的 `GmacAndGeneralCfg()`
**从未被调用（死代码）**。实际执行的初始化序列缺了：

1. **`0x1fe00430` 的 `0x12` 位（DVO0/DVO1 引脚输出使能）**——`PcieEarlyConf()`
   只 OR 了 `0x30000`（pcie0/pcie1）。DVO 引脚不开，DC 配得再对，像素数据也到不了
   SII9022A。**第一杀手。**
2. **`0x1fe00420` 的上位使能位**（出厂实测值 `0x3fd19`，含源码注释所称 i2c0/i2c1
   使能）——`UartPinMuxInit()` 只把低 4 位改为 `0x3`。若 i2c1 使能位复位默认不为 1，
   SII9022A 的 I2C 初始化失败，芯片停在掉电状态，TMDS 无输出。

**已逐项排除嫌疑的环节**（与 PMON 一致或等效）：I2C 底层时序/分频、9022A 寄存器
序列（0xc7/0x1b-0x1d/0x1e/0x1a）、DC pipe 全部寄存器与时序参数、像素 PLL 搜索算法、
SEC 五路 PLL（SYS/DDR/DC/PIX0/PIX1）、DSC/FDF 编入与 DEPEX（PciEnumerationComplete）、
OverclockDxe（只碰 CPU PLL 0x1fe00480）、PCI 主机桥窗口与 DTS 自洽性。

**修复方案（→ v8）**：

| # | 位置 | 改动 |
|---|---|---|
| 1 | `PcieEarlyConf()` | `SYSCONF(0x430) |= 0x30000` 改为 `|= 0x30012`（补 DVO0/DVO1 引脚输出） |
| 2 | `UartPinMuxInit()` | 追加 `Value |= 0x3FD10u`（出厂 0x3fd19 去掉低 4 位；低 4 位保持 0x3，不动 uart 复用） |
| 3 | `LoongsonDisplayDxe.c` | `EFI_HANDLE Handle;` → `Handle = NULL;`（未初始化句柄传给 InstallMultipleProtocolInterfaces，可能致 GOP 安装失败/异常） |
| 4 | `LoongsonDisplayDxe.c` | 帧缓冲改用 `AllocateMaxAddress = 0x0EFFFFFF`（对齐 PMON 低窗 0x05000000 行为，排除 DC DMA 够不到 0x90000000+ 高窗的风险） |

**v8 刷机后判读**：串口出现 `SII9022A not found on I2C1` → I2C1 使能位仍不对；
出现 `GOP ready` 但仍黑 → 复核 DVO 位；两者补齐后预期直接出发光龙 logo。

### P6 BDS 从不自动启动 Shell（v8 前后，QEMU 闭环测试发现）

**现象**：QEMU `ls2k` 上固件一路跑到 BDS，串口收在
`Process PlatformRecovery0000 ...` / `[Bds] Unable to boot!`，然后是
`CpuDeadLoop()`。

**定位**：Shell 其实**注册成功**了（自写诊断打印
`Boot0000 attr=0x101 active=1 EFI Internal Shell`，`attr` 的 `0x100` 即
`LOAD_OPTION_CATEGORY_APP`）。问题在 BdsDxe 的自动启动循环：

```c
// MdeModulePkg/Universal/BdsDxe/BdsEntry.c:406  (BootBootOptions)
if ((BootOptions[Index].Attributes & LOAD_OPTION_CATEGORY) != LOAD_OPTION_CATEGORY_BOOT) {
  continue;      // ← CATEGORY_APP 的项被无条件跳过
}
```

`LOAD_OPTION_ACTIVE | LOAD_OPTION_CATEGORY_APP` 是从 OVMF 照抄的写法。OVMF 不出事是
因为它编了 `BootManagerMenuApp`：所有 boot option 都启动失败后
`PlatformBootManagerUnableToBoot()` 会拉起 Boot Manager Menu，用户再手选 Shell。
本仓库的 `QEMU_FIT` 构建为把 LZMA 流塞进 QEMU 的 1MB 复位窗口，把
`BootManagerMenuApp` 排除了 → 既没有可自动启动的项，也没有菜单 → 死循环。

**修复**：Shell 改用 `LOAD_OPTION_ACTIVE`（不带 `CATEGORY_APP`）。
`EfiBootManagerAddLoadOptionVariable(..., MAX_UINTN)` 把它追加到 `BootOrder` 末尾，
真机上 `EfiBootManagerRefreshAllBootOption()` 枚举出的磁盘项仍排在前面先试，
Shell 只在其它都启动不了时兜底。

### P7 `PcdShellLibAutoInitialize` 挂在错误组件上 → Shell 一启动就 ASSERT（**真机同样中招**）

**现象**：P6 修好后串口出现
`BdsDxe: starting Boot0000 "EFI Internal Shell" from Fv(...)/FvFile(7C04A583-...)`，
紧接着 `ASSERT [Shell] AutoGen.c(821)`，`Status = Not Found`。

**定位**：AutoGen.c:821 那行对应 `ShellLibConstructor`。该构造函数在
`ShellPkg/Library/UefiShellLib/UefiShellLib.c:378-409` 只有当 **Shell 协议**
（或更老的 EDK `ShellEnvironment2` + `ShellInterface`）已经存在时才返回
`EFI_SUCCESS`，否则返回 `EFI_NOT_FOUND`。Shell 作为 boot option 运行时，这些协议
由 Shell 自己的入口点安装，**严格晚于库构造函数**。上游的解法是让构造函数不做事：
`UefiShellLib.c:440-442` 里 `PcdShellLibAutoInitialize == 0` 就直接返回 `EFI_SUCCESS`。

本仓库 DSC 里这个 PCD 只写在 `DpDynamicCommand.inf` 的组件块下，
`Shell.inf` 的组件块**没有写** → 用 `ShellPkg.dec` 的默认值 `TRUE`。

**修复**：给 `Shell.inf` 的组件块补
`<PcdsFixedAtBuild> gEfiShellPkgTokenSpaceGuid.PcdShellLibAutoInitialize|FALSE`
（与 OVMF 的 `ShellComponents.dsc.inc` 一致）。

**影响范围**：这条与 QEMU 无关。真机从 Boot Manager Menu 里选 Shell 也同样会挂——
即"BIOS 能进设置中心，但进不去 Shell"，只是 HDMI 黑屏掩盖了它。

### P8 QEMU_FIT 构建缺 `gEfiFormBrowser2ProtocolGuid` → `BmRepairAllControllers()` 断言

**现象**：P7 修好后 `ASSERT [BdsDxe] BmDriverHealth.c(553)`，`Status = Not Found`。

**定位**：`EfiBootManagerBoot()` 在每次启动前都会调
`BmRepairAllControllers(0)`（`BmBoot.c:2015`），而它开头就
`LocateProtocol(gEfiFormBrowser2ProtocolGuid)` 并 `ASSERT_EFI_ERROR`
（`BmDriverHealth.c:550-554`）。QEMU_FIT 构建排除了 `SetupBrowserDxe` /
`DisplayEngineDxe`，该协议不存在。函数本身留了逃生口——
`IsZeroGuid(PcdDriverHealthConfigureForm)` 就直接返回——但该 PCD 的默认值是
`{0xf4,0xd9,0x96,0x42,...}`，非零。

**修复**：QEMU_FIT 分支把 `PcdDriverHealthConfigureForm` 置为 ZeroGuid
（`Loongson2K1000Pkg.dsc` 的 `[PcdsFixedAtBuild]`）。真机构建含 `SetupBrowserDxe`，
行为不变。

### 同轮修掉的其它断言（QEMU 闭环）

| 断言 | 根因 | 修复 |
|---|---|---|
| `DxeMain.c(578)` — RTC 架构协议缺失 | `LsRealTimeClockLib::MapRtcResources()` 里 `gDS->AddMemorySpace()` 对已被平台资源 HOB 描述为 MMIO 的区间返回 `EFI_ACCESS_DENIED`（GCD 只接受 NonExistent 区间） | 容忍 `EFI_ACCESS_DENIED`（RUNTIME 属性由 `CoreConvertSpace()` 对 MMIO 描述符强制置位，不缺） |
| `PciHostBridgeDxe` Out Of Resource | `PCI_ROOT_BRIDGE_APERTURE` 是 `{Base, Limit, Translation}`，原代码把**大小**填进了 Limit（`Limit < Base` → 所有窗口视为空） | `{0x18008000, 0x1800FFFF}` / `{0x60000000, 0x7FFFFFFF}`；并把 root bridge 改为堆分配（静态数组会被 `PciHostBridgeFreeRootBridges()` 释放两次） |
| `PlatformBm.c(777)` — BootManagerMenu 不可用 | 平台没编 `BootManagerMenuApp` 时 `PlatformRegisterOptionsAndKeys()` 直接断言 | 降级为 `DEBUG_WARN` 并返回（F2/ESC 不映射） |

---


### P9 无串口时的可观测性（v9 解决）

**问题**：真机调试依赖串口，但 TTL 引脚需改复用、RS232 需适配器，多次出现"刷完什么也看不到"。

**解法**：固件把启动里程碑写进 NOR 的专用窗口（`0x360000-0x370000`），上电后用编程器读回、
离线解码。**机制的唯一表述见 [BOOTLOG.md](BOOTLOG.md) §2**（固定槽位、只编程不擦除、
`0x5A` 标记）。两条必须一起读的现状：① 当前板级构建把这条通路编译掉了
（`BOOTLOG_FLASH_ENABLE=0`，`LoongsonBootLogLib.c:130-132`）⇒ 日志区为空**不能**推出「没跑到」；
② 另有独立的裸标记通道 `LoongsonBootMark`（地址 `0x36F000` 扇区；默认同样编译掉，
要产生标记须把库里的 `BOOTMARK_FLASH_ENABLE` 改成 1），其地址规则与旧地址失效原因见 BOOTLOG.md §2
与 [BRINGUP.md](BRINGUP.md) v13/v16 节。

## 3. 当前状态与待验证项（v7 → v8）

**v7 = v2 + v3 + v6 + 引脚复用修复**，已烧入并整片回读校验
（整片 MD5 `3b76cc79d9184ff9b932613671bec607`）。

**v7 真机结果**：良好供电下**启动正常**（上电闪一下、进入 Boot）✅；
**HDMI 黑屏** ❌ —— 根因已定位为 P5（DVO 引脚输出/I2C1 使能所在函数是死代码），
修复方案见 P5 表格，待出 v8 验证。

**v8 刷机后判读**：

| 症状 | 结论/下一步 |
|---|---|
| HDMI 出 logo + 设置中心 | P5 闭环，移植主体完成 |
| 串口有 `SII9022A not found on I2C1` | I2C1 使能位仍不对 → 回查 `0x1fe00420` 实值 |
| 串口有 `GOP ready` 但仍黑 | DVO 位未生效 → 回查 `0x1fe00430` 实值 |
| 串口卡在 DXE | 查 PCIe/NVMe/USB 枚举日志 |

---

## 4. 资产清单

| 资产 | 位置 / MD5 |
|---|---|
| 原厂 PMON 整片读件（原文件已删除，以下仅为历史路径和 MD5） | `~/Downloads/CH341A/W25Q32_dump_20260915_115813.bin`，`d1d3da6bcea4067bb5b67f54e1f3415d` |
| v7 整片镜像（当前板上内容） | `~/Downloads/ls2k-new-v7/UEFI_4MB_v7.bin`，`3b76cc79d9184ff9b932613671bec607` |
| 各版镜像 v2–v6 | `~/Downloads/ls2k-new*/`，MD5 见 BRINGUP.md |
| 阶梯探针（低窗口取指诊断） | `~/Downloads/ls2k-new/PROBE_nor_window_test.bin`，`27b2c9c67a9ec808149287c80c2426e8` |
| 烧录脚本（备份→复读校验→写→回读比对） | `~/Downloads/CH341A/flash_v*.sh`、`flash_pmon_restore.sh` |
| 串口抓取工具（支持 CH340/STM32 桥） | `stm32-rs232-bridge/capture.py` |
| 出厂固件逆向工具（探针生成器） | `tools/make_nor_probe.py` |
| 2K1000LA 处理器用户手册 | 中科大镜像（233 页 PDF，引脚复用/寄存器依据） |

## 5. 关键硬件事实（速查）

- **调试串口**：UART0 @ `0x1fe20000` → RS232 收发器 → 排针 59(TXD)/60(RXD)，GND 57/58；
  PMON 早期分频 54（PLL 前）→ 68（PLL 后，125MHz APB）；8N1；FCR=0x47
- **TTL 口**：UART3 @ `0x1fe20300` → 排针 8(TX)/10(RX)/9(GND)（手册 8/10 双印 TXD 为笔误）；
  需 **`0x1FE00428` 的 `uart0_enable[3:0]` 非 0x1** 才接通引脚（4 线模式 `0x3` =
  uart0+uart3，本轮写的是出厂运行态的 `0xF` = uart0+3+4+5，见手册表 5-3）。
  **v7 写的是 `0x1FE00420`，按手册不产生这个效果**；本轮补写 `0x428`（见 [BRINGUP.md](BRINGUP.md) v16 节三）
- **UART4/5**：53/54、55/56；需 `uart0_enable=0xF`（2 线全开），默认死
- **引脚/功能复用寄存器共两个**：`0x1FE00420`（通用配置 0，表 5-2：gmac/hda/i2s/lio/sata 选择位）——
  出厂 PMON 实际写 `|= 0x3fd19`（我反汇编核实，地址 `0x1c0015f4-0x1c001610`）；
  `0x1FE00428`（通用配置 1，表 5-3：`uart0/1/2_enable` + `uart1/2_sel`）——
  **UART 复用位在这里，不在 `0x420`**（2026-09-19 更正）
- **通用配置 2**：`0x1fe00430`；出厂 PMON 实际写 `|= 0x30012`（pcie0/pcie1 +
  **DVO0/DVO1 引脚输出使能 `0x12`**——HDMI 通路必需，出厂二进制 0x15e4 处实锤）
- **蜂鸣器**：GPIO39，PMON 每次开机一声；连续响 = 反复重启的指纹
- **供电**：5V ≥2A Type-C，**必须快充线**；不足则 DDR/PLL 电流尖峰引发复位循环
- **启动窗口**：`0x1C000000-0x1C0FFFFF` 共 1 MB，整段是 SPI Flash 的**只读 memory 空间**
  （手册表 6-1 印刷 p.65、§10.2 p.103）；固件在此 **XIP 取指**。**「只映射前 256KB / 拷入片上 SRAM」
  是错的**（2026-09-19 更正）。我们的方案是 SEC 全程 `CRMD.DA=1` 直址访问；PMON 则把
  `.data/.bss` 放进 `0x90000000` 的 256KB 锁定缓存、控制流仍在 flash（09 号 §2.2）
- **EJTAG**：从 CPU 引出但未焊连接器；官方 `la_dbg_tool_usb` 支持 2K1000LA，
  开源替代 pico-loongson-ejtag（RP2040）
