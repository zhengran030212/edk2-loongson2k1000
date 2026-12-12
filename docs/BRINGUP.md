# 真机调试过程记录（bring-up log）

> 以下为 2026 年 9 月的历史记录。板主反馈此前发布镜像均未在其板上正常开机。 当前版本、模拟器及实机状态见[本次复核](REVIEW.md)。

按时间顺序记录把 EDK II 从「QEMU 能跑」带到「真机教育派」的每一步：现象、定位、
修改、结论。每一节对应仓库里的一次（或一组）提交，镜像 MD5 可用于对照手头的产物。

反向阅读也成立：从现象（串口无声 / 复位灯闪 / HDMI 黑）出发，能在本文件里找到
当时的原因与修法。

---

## 背景：为什么真机和 QEMU 表现不同

移植最初在 QEMU（`OvmfPkg/LoongArchVirt`）上验证：图形 BIOS、中文 LVGL 设置中心、
超频页、OpenWrt 启动全部工作。刷到教育派真机后**串口零输出、HDMI 黑屏**。
后续全部调试都在回答同一个问题：真机和 QEMU 差在哪。

关键差异（后来逐条证实）：

| | QEMU | 真机（教育派） |
|---|---|---|
| 串口定位 | FDT（QEMU 生成的设备树） | 无 FDT 可用（见 v2） |
| 地址映射 | 加载器映射整个地址空间 | 启动窗口 `0x1c000000` 起 1 MB（手册表 6-1 印刷 p.65；§10.2 p.103 原文：整段是 SPI Flash 的**只读 memory 空间**），镜像在此 XIP 取指。**「启动 ROM 只把 NOR 前 256KB 拷进片上 SRAM」是错的**（2026-09-19 更正：手册无此划分，PMON 的早期栈实测在 PA `0x90040000`）|
| UART 实例 | 只有一个 virtio/16550 | 12 个 UART，引脚复用决定哪些活着（见 v5/v6） |

---

## v1（commit 02515f0..b195a10 之前）——「零输出」的最初形态

**现象**：刷入后串口（RS232，教育派 59/60 脚）一个字节都没有；HDMI 黑屏。

**当时已知**：
- 镜像本身完整（CH341A 写入后回读 MD5 一致）；
- 用 STM32 桥短接 DB9 做回环，桥本身 32KB 连续流零丢失——**读取链路是好的**；
- 教育派 59 脚能量到 −5.14V（RS232 空闲 mark），60 脚 −5.41V——**接线方向正确**。

---

## v2（commit 6a54de7）——串口库不依赖设备树

**定位**：`SerialPortLib` 用的是 OvmfPkg 的 **FDT 版 16550 库**。它先查 CSR KS1，
再从 `PcdDeviceTreeInitialBaseAddress` 指向的设备树里解析 `stdout-path`。真机上两者
皆空 → `GetSerialRegisterBase()` **返回 0**，且不回退：

```c
if (RETURN_ERROR (FdtSerialGetConsolePort (Base, &SerialConsoleAddress)))
  return (UINTN)0;          // ← 之后所有 DEBUG() 写到地址 0
```

所有 PEI/DXE 的 `DEBUG()` 输出写到地址 0 并在"地址 5"轮询一个永远不就绪的 LSR。

**修改**：新增 `Library/Loongson2KSerialPortLib`，直接用 SoC 固定 MMIO 地址驱动
UART0（`0x1fe20000`，时钟 125MHz，分频 68 = `125M/(16×115200)`），不依赖 FDT 与 KS1；
`PlatformHookLib` 换成 Null 实现。QEMU 目标不受影响（它用独立的 DSC，
串口在 `0x1fe001e0`，继续用 FDT 库）。

**产物**：`UEFI_4MB_ls2k1000la_v2.bin`，MD5 `9516dfc227d9947f0d61d4193c46fcf3`。

**结果**：真机仍然零输出 → 说明问题比"PEI 之后没打印"更早，SEC 本身就没跑到打印。

---

## 逆向原厂 PMON（无代码修改，方法论记录）

用户要求对出厂固件做逆向对比。备份镜像 `W25Q32_dump_20260915_115813.bin`
（MD5 `d1d3da6bcea4067bb5b67f54e1f3415d`，两次复读一致）。

工具链：本机 capstone 5 无 LoongArch 后端 → 升级 capstone 6.0.0a9 ✓。
逆向过程中所有指令编码都用**出厂二进制的真实字节**交叉校准（校准过程本身揪出了
自制编码器的 3 处错误）。

**逆向确认与我们的移植一致的**（不需要改）：

- UART0 `0x1fe20000`；早期分频 `0x36`=54（PLL 前）、PLL 后 `0x44`=68；8N1；FCR=`0x47`
- 内存映射 `0x200000+0xee00000` / `0x90000000+0x70000000`（与出厂内嵌 DTB 完全一致）
- `watchdog_close`（清 `0x1fe00500` 与 `+0x10` 的 bit3）逐字节相同
- APB BAR 配置代码（`0xfe00001010 = 0x1fe20000`）等价

**逆向发现的两个真实差异**（→ v3）：

1. **顺序**：PMON 是「SPI 提速 → **APB BAR** → 看门狗 → **UART 初始化** → 打印」；
   我们是「**UART 初始化 → 打印 banner** → … → **APB BAR**」。调试串口挂在 APB BAR
   之后——banner 写进了尚未路由的地址，全部丢失。
2. **SPI 读时钟分频**：出厂二进制写 `0x27`；我们写的 `0x17` 只是 PMON 源码里
   `BOOT_SPI_FREQ` 未定义时的默认值。

另发现 PMON 会把 `.data/.bss` 拷进 **256KB 锁定缓存**（`LOCK_CACHE_SIZE = 0x40000`）。
**2026-09-19 更正**：那次拷贝搬的是数据、不是控制流——出厂二进制里 `start.S:507-523` 编出来的
跳转目标是 `PHYS_TO_CACHED(flash 地址)`（dump 反汇编 `0x1c005a0c-0x1c005a2c`），所以 PMON 仍然
**从 flash 取指**。「PMON 从片上 RAM 执行所以能边写 flash」这句话（v13 节引用过）**不成立**。

---

## v3（commit d144ab2）——SEC 启动顺序对齐 PMON

**修改**：
1. `PreMemInit()` 改为 PMON 的顺序：SPI 提速 → APB BAR → 看门狗 → UART 初始化 → 打印；
2. SPI 分频 `0x17` → `0x27`。

**产物**：`UEFI_4MB_v3.bin`，MD5 `f59544a6be922591b73b21456be24adb`。

（此版未单独上机验证——与 TTL 切换合并成了 v4。）

---

## v4（commit 921d853）——控制台切到 TTL 串口

用户要求改用 TTL。教育派共 3 路 LVTTL + 1 路 RS232；当时无法确认引脚复用状态，
所以做成**主口 UART3（TTL，8/10）+ 镜像 UART0（RS232）**双路输出。
DTB 增加 `uart3` 节点、`stdout-path` 指向 TTL 口。

**接线**（教育派排针）：**8 = TXD3，10 = RXD3，9 = GND**；CH340 电平跳线拨 **3.3V**。
（手册 8/10 两行都印成 `UART3_TXD`，系笔误；8=发/10=收，符合 53/54、55/56 的成对规律。）

**产物**：`UEFI_4MB_v4.bin`，MD5 `048286165aa1b328930142025ba8a675`。

---

## v5（commit 0456af1）——四路串口输出（含一次错误决策）

用户提出"不止一个 TTL 串口"。改为**四路全输出**（UART0/3/4/5）+ 四路输入轮询；
镜像口采用有上限的等待（防未挂时钟的 UART 永不就绪把固件卡死）。

**产物**：`UEFI_4MB_v5.bin`，MD5 `5fd0fe4574ba87f8c530ae7f60a854fd`。
烧写记录：备份 MD5 `27ffcbd7778a91cbad83cec949f65756`（上一版），写入回读一致 ✓。

**上机结果**：**复位灯持续闪烁 + HDMI 黑** —— 复位循环。

---

## v6（commit ca04c90）——修复复位循环

### 根因一（结构性，v1 起就存在）：SEC 开分页却无页表

- `CRMD=0xb0` → PG=1、DA=0（分页翻译）；
- **复位循环的根因是 `CRMD=0xb0`（DA=0、PG=1）且没有页表**：写完 CRMD 后的第一条取指就走 TLB → 异常 → `EBASE` 未设 → 跳飞 → 外部看门狗复位 → 循环（2026-09-19 更正）。「启动 ROM 只映射前 256KB」无手册依据、是臆造（10 号 §7.2）。下面那张 FFS 解析表保留——它证明的是「压缩 DXEFV/DTB/PEI 临时栈都在低 1 MB 之外」，**不是**「256KB 之外不可执行」；
- 固件卷布局（对 v6 产物解析 FFS 得到）：

  | 文件 | 偏移 | 说明 |
  |---|---|---|
  | SEC | 0x000FE8-0x013014 | ✓ 256KB 内 |
  | PEI_CORE | 0x013FE8-0x02A074 | ✓ |
  | **压缩 DXEFV** | **0x0467E0-0x154396** | ✗ 288KB 起 |
  | DTB 目的地址 | 低地址 DRAM | ✗ 无映射 |
  | PEI 临时栈 | DRAM | ✗ |

- 第一次越界访问 → **TLB 异常** → EBASE 尚未设置 → 跳到垃圾地址 → 外部看门狗复位 → 循环。
  QEMU 无此问题因为其加载器映射了整个地址空间。
- **删掉「伏笔」这一条**：PMON 往锁定缓存里拷的是数据段，控制流走 flash 的 cached 别名
  （见「逆向原厂 PMON」节的更正与 09 号 §2.2），所以「PMON 从不依赖 256KB 之外的取指映射」
  **不成立**；出厂镜像 1 MB 以上全为 `0xFF` 也只是擦除态，不能当映射范围的证据

**修改**：`CRMD` `0xb0` → `0xb8`（**DA=1 直接寻址**，优先级高于 PG）。SEC 全阶段
直接物理访问、不查 TLB；后续阶段照常建页表。已在产物中反汇编核实
（SEC 入口 `ori $t0, $zero, 0xb8` ✓）。

### 根因二（v5 引入）：串口打到了未启用的 UART

查《龙芯 2K1000LA 处理器用户手册》（233 页）：

- 表 15-1：UART 基址 = BAR + (UART 号 << 8) → UART0/3/4/5 = `0x1fe20000/300/400/500`；
- 5.2 节：`uart0_enable` **默认 0x1 = 4 线模式 =「uart0 + uart3」**；
- 表 2-22/2-39：UART4/UART5 仅在 4×2 模式下存在。

即默认只有 **UART0 + UART3** 活着；v5 的四路输出有两路在打未复用、未挂时钟的串口。

**修改**：收敛为 UART0（RS232，59/60，主口）+ UART3（TTL，8/10，镜像）。
另：`GmacAndGeneralCfg()` 中 `SYSCONF(0x420) |= 0x1f49` 会破坏 `uart0_enable`，
但该函数未被调用（死代码），记录在案。

**产物**：`UEFI_4MB_v6.bin`，MD5 `ffdedf63200887a7798606f8f1679423`（固件卷
`36295842fae9906b8c6a868dd04f68a1`）。

**上机预期**：复位灯不再闪；串口输出 `Loongson2K1000LA EDK2 SEC booting...` 起
的 SEC/DDR 日志；DDR 顺利则 HDMI 出 logo 与设置中心。

---

## v8 ——HDMI 黑屏根因修复（DVO 引脚输出 + I2C1 使能）

**现象（v7 上机）**：良好供电下正常进 Boot（上电闪一下），HDMI 全程黑屏。

**根因（出厂二进制实锤）**：逆向出厂 PMON 备份，0x15e4 处 `0x1fe00430 |= 0x30012`
（pcie0/1 + **DVO0/DVO1 引脚输出使能 0x12**），0x1604 处 `0x1fe00420 |= 0x3fd19`
（含 i2c0/i2c1 使能）。这两处完整写入只存在于 `GmacAndGeneralCfg()`——而该函数
**从未被调用（死代码）**；`PcieEarlyConf()` 只 OR 了 `0x30000`，DVO 引脚没开，
SII9022A 收不到像素时钟；I2C1 使能位也可能缺失导致 9022A 初始化失败。
（逆向注意：capstone 6.0.0 对部分 `lu52i.d` 编码解码失败会静默截断反汇编流，
关键序列需手工解码核对。）

**修改**：
1. `PcieEarlyConf()`：`SYSCONF(0x430) |= 0x30000` → `|= 0x30012`；
2. `UartPinMuxInit()`：追加 `Value |= 0x3FD10u`（出厂上位使能位，低 4 位保持 0x3）；
3. `LoongsonDisplayDxe`：GOP 句柄初始化 `Handle = NULL`（原为未初始化栈值）；
4. `LoongsonDisplayDxe`：帧缓冲改 `AllocateMaxAddress = 0x0EFFFFFF`
   （对齐 PMON 低窗 0x05000000 的已验证行为）；
5. `LoongsonDisplayDxe`：GOP Blt 去掉 R/B 互换——PMON `FILL_32BIT_X888RGB`
   原样存 `0x00RRGGBB`（`VIDEO_FB_LITTLE_ENDIAN` 未定义，`SWAP32` 是恒等），
   与 GOP 声明的 `PixelBlueGreenRedReserved8BitPerColor` 及 BltPixel 布局一致，
   原 swap 会让 UEFI 侧绘制内容红蓝颠倒；顺带补上 `EfiBltVideoFill` 缺失的
   cache flush，并把 `EfiBltBufferToVideo` 的 flush 范围修正为按 stride 跨行
   （原 `Width*4*Height` 连续区间在部分区域 blt 时漏刷）。

**上机预期**：HDMI 出发光龙 logo 与设置中心。判读：串口有
`SII9022A not found on I2C1` → 查 `0x1fe00420`；有 `GOP ready` 但黑 → 查 `0x1fe00430`；
画面红蓝互换 → 回查 Blt/PMON 像素序。

---

## QEMU `ls2k` 闭环烟测 —— 上机前先证明固件本身能跑

**为什么做**：到 v8 为止，每次判断"固件到底行不行"都要烧一次真机，而真机只有
RS232 一路输出（HDMI 还黑，P5），一次上机成本很高。QEMU 的 `ls2k` 机器建模了
2K1000LA 的 CPU / DDR / PCI / 串口，可以把**同一份 `UEFI.fd`** 从 SEC 一路带到
BDS —— 反馈快、可反复重跑，用来把"刷上去看运气"换成"先在模拟器里跑通"。

**板级参数的来源**：内存映射（`0x200000+0xee00000` / `0x90000000+0x70000000`）、
UART0 分频（PLL 前 54 / 后 68）、`0x1fe00420` 与 `0x1fe00430` 两处使能位，都来自
逆向出来的出厂 PMON（见上文 v3 / v8 两节），与 QEMU 的建模逐项交叉核对过。

**QEMU `ls2k` 的两个硬限制**（决定了这个镜像要怎么出）：

| 限制 | 后果 | 处理 |
|---|---|---|
| NOR 只读窗口只有前 1MB（`0x1c000000-0x1c0fffff`，`romd`），窗口之外读回 0、写入丢弃 | `DxeIpl` 解压 `FVMAIN_COMPACT` 时越过 1MB 会被截断 | 压缩后必须 < 1MB：当前用量 811,040 B（卷容量 `0x370000`，22%） |
| flash 窗口的写入被丢弃 | 变量存储永远格式化失败，`gEdkiiNvVarStoreFormattedGuid` 无人安装 → DxeCore 断言 | `-D QEMU_FIT=TRUE` 用 `LoongsonQemuNorFlashDeviceLib` 在 DRAM 上模拟 NOR 语义，变量区搬到低 DDR 空洞 `0x0F000000` |

**跑通这条路径时修掉的缺陷**：P6（BDS 不自动启动 Shell）、P7
（`PcdShellLibAutoInitialize` 挂错组件，Shell 一启动即 ASSERT —— **真机同样中招**）、
P8（QEMU_FIT 缺 `gEfiFormBrowser2ProtocolGuid`），以及 RTC / PCI root bridge
两处断言。全部根因见 [STATUS.md](STATUS.md)。

**结果**：

```
BdsDxe: loading Boot0000 "EFI Internal Shell" from Fv(5D19A5B3-...)/FvFile(7C04A583-...)
UEFI Interactive Shell v2.2
EDK II
UEFI v2.70 (EDK II, 0x00010000)
Mapping table
map: No mapping found.
Press ESC in 2 seconds to skip startup.nsh or any other key to continue.
Shell>
```

同一镜像在 `QMEM=2048` 与 `QMEM=1024` 下都到达 `Shell>`（变量区在 `0x0F000000`，
两种内存下都在低窗口中）。

**这条路径覆盖不到什么**（别误读结论）：**出厂** 3.1 QEMU 的 `ls2k` 不建模 DC / SII9022A / I2C，
所以那一次闭环**只**证明了「SEC → PEI → DXE → BDS → 控制台 → Shell」这条软件链路成立。
**2026-09-17 更新**：8.2 移植版已补建模 SII9022A（I2C1@0x39）与 DC 平面窗口，HDMI 通路在
那里已能验证（screendump 非黑 100%），见 [QEMU-PORT.md](QEMU-PORT.md) §3.4 与 QEMU-PORT.md:314-316 的待办。

> 后续进展（2026-09-16 深夜）：正在把 `ls2k` 机器移植到 **QEMU 8.2**（`foxsen/qemu-up`
> 的 `ls2k1000` 分支）并**补建模缺失外设**——`hw/display/sii9022.c`（SII9022A HDMI
> 发送器）已挂到 I2C1 @ `0x39`，另有 `ls2k_apb.c` / `ls2k_pci_stub.c` 及一批逐 fault
> 补的寄存器。固件在新 QEMU 上已从「46 字节串口」推进到 PEI，当前卡在双核 host
> SIGSEGV。细节见 [QEMU-PORT.md](QEMU-PORT.md)，接手入口见 [HANDOVER.md](HANDOVER.md)。

---

## 镜像版本一览

| 版本 | commit | 整片镜像 MD5 | 要点 | 真机结果 |
|---|---|---|---|---|
| v2 | 6a54de7 | `9516dfc2...fcf3` | 原生串口库 | 零输出 |
| v3 | d144ab2 | `f59544a6...4adb` | SEC 顺序 + SPI 分频 | （并入 v4） |
| v4 | 921d853 | `04828616...a675` | 控制台切 TTL+镜像 | （并入 v5） |
| v5 | 0456af1 | `5fd0fe45...54fd` | 四路输出 | **复位循环** |
| v6 | ca04c90 | `ffdedf63...9423` | DA=1 + 串口收敛 | （并入 v7） |
| v7 | c76951b | `3b76cc79...c607` | UART3 引脚复用 | **启动正常**，HDMI 黑 |
| v8 | （本提交） | 见 CI 产物 | DVO/I2C1 使能 + GOP 修复 | 待验证 |

整片镜像 = 新 `UEFI.fd`（0x0-0x370000）+ 保留变量区（0x370000-0x400000）。
原厂 PMON 备份：MD5 `d1d3da6bcea4067bb5b67f54e1f3415d`（恢复用，务必保留）。

## 烧写与回读

```bash
cd ~/Downloads/CH341A
./flash_beep3.sh <镜像.fd>   # 先读前 1MB → 写 → 回读，按 len(镜像) 截断比对（唯一正确的比对）
```

**校验规则（唯一可引用的写法）**：把回读文件**截断到镜像长度**再逐字节比（`flash_beep3.sh:42-54`）——
flashrom 的布局读（`-l 布局 -i 区域`）返回的是**整片 4 MB** 文件、且区域外一律填 `0x00`。

- ❌ **不要引用 `flash_1m.sh` 的比对**：它拿 `read(0x100000)` 跟 `read(0x100000)` 比，镜像是
  983,040 B、回读是 4,194,304 B（`read` 返回 1,048,576 B），**长度必然不等 ⇒ 永远打印「不一致 ✗」**。
  我用真实文件复现（照抄 `flash_1m.sh` 旧比对）：`uefi_mark3.fd` vs `post_1m_20260919_211447.bin`
  → `len(img)=983040 len(got)=1048576 verdict=不一致`。该脚本已按 `flash_beep3.sh` 的写法修正。
- ❌ 也不要用布局读判断「1 MB 以上没被写」：那 3 MB 的 `0x00` 是填充值不是芯片内容
  （出厂 dump 与 21:01 的无布局整片读里该区都是 `0xFF`）。
- 1 MB 以上的判读只能看**无布局整片读**（`read_and_check.sh`）。实测
  `readback_marks_20260919_211728.bin`：`0x360000-0x370000`、`0x100000-0x360000` 全 `0xFF`，
  `0x3B0000-0x3FFFFF` 全 `0x00`。

## 下一步（若 v6 仍有问题）

- 串口有输出但停在某一行的：
  - 停在时钟阶段（`Soft CLK SEL adjust`）→ 核对 PLL 参数与 PMON 的差异；
  - 停在 `Start Init Memory` → DDR 参数表（`loongson_mc2_param.S`）与本机颗粒不符，
    需按出厂 PMON 的 AUTO_DDR_CONFIG 路径重核；
- 完全无输出且仍复位循环 → 刷阶梯探针 `PROBE_nor_window_test.bin`
  （MD5 `27b2c9c67a9ec808149287c80c2426e8`，5 级阶梯沿低窗口逐级外跳，
  打印到第几级＝低窗口取指真实上限）；
- 串口通、卡 DXE → 接着查设备枚举日志（PCIe/NVMe/USB）与 HDMI 通路
  （DC PLL、SII9022A 的 I2C 时序）。

---

## v8（待上机）——真机镜像（含 P5 显示修复）

| 项 | 值 |
|---|---|
| 整片镜像 | `~/Downloads/ls2k-new-v8/UEFI_4MB_v8.bin` |
| **MD5** | `eeb876f5ddb4eec415178b1003b93261` |
| 固件卷 MD5 | `c78f0687707b56d39971be8a34cb97b4` |
| 变量区 | 沿用板上 v7 的变量区（0x370000-0x400000） |
| 内容 | P5 修复（DVO 引脚输出 + I2C1 使能启用）+ GOP Blt 修复 + QEMU 闭环期间的全部真机侧修订 |

构建来源：工作区（含未提交的 QEMU 支持改动，与 QEMU 闭环所用源码一致）。
**上机判读**：HDMI 出龙 logo + 设置中心 → P5 闭环；`SII9022A not found on I2C1` → 回查
0x1fe00420 实值；`GOP ready` 仍黑 → 回查 0x1fe00430 的 DVO 位。

QEMU 侧同日达成闭环（SEC→Shell>，截图非黑），过程与配方见 QEMU-PORT.md。

---

## v9（已刷入待验证）——Flash 进度日志（黑匣子）

| 项 | 值 |
|---|---|
| 整片镜像 | `~/Downloads/ls2k-new-v9/UEFI_4MB_v9.bin` |
| **MD5** | `035cc3138ee0170be003f1bba89e623f` |
| 固件卷 MD5 | `c6eaac973b902aa106af2cff65d4ae0e`（0x360000） |
| 烧录记录 | 写入 VERIFIED、整片回读一致（2026-09-18 17:03） |

**新增能力**：固件把 26 个启动里程碑写进 NOR 的 `0x360000-0x370000`，
所以**没有串口也能知道跑到哪一步**——上电后取下芯片用 CH341A 读、跑
`tools/read_bootlog.sh` 即出结论。详见 [BOOTLOG.md](BOOTLOG.md)。

**布局变化**：FV 从 0x370000 缩到 0x360000（实际占用 1.40 MB），腾出 64KB 作日志区；
变量区仍在 0x370000 不变。

**QEMU 验证**：窗口扩到 4MB（真机芯片大小）、去掉本地总线 flash 对 1MB 以上的遮蔽后，
同款固件在 QEMU 里正确写出并可解码全部 SEC+PEI 里程碑 ✓；解码器另用合成用例覆盖
DXE/BDS 事件码 ✓（板级镜像在 QEMU 里卡在 DxeIpl 解压 10.4MB 卷，是模拟器速度问题）。

**上机判读**：取下芯片读日志——若显示到 `0x30 BDS` 且 HDMI 亮 = 全通；停在
`0x0B` = DDR；停在 `0x2B/0x2D` = 显示通路；连日志头都没有 = 极早期或编程通路问题。

---

## v11（待刷）——把 flash 日志摘出启动路径，蜂鸣器改成扫频

前面两次上机都是**一声都没有**，这一版针对这两处根因各动一次手。

### 一、flash 日志从启动路径编译掉（`BOOTLOG_FLASH_ENABLE=0`）

`LoongsonBootLogBoot()` 挂在 SEC 的**第一条**指令后面，而它做的事是写 SPI 控制器的
`SPSR`/`SPER`/`SPCR`/`PARAM2`——**CPU 自己的取指正走在这个控制器上**。这条路径从加进来
起就没有产出过一个可读字节（`0x360000` 的日志区始终是空的），却在每次上电最先执行，
是"连第 1 声都没有"的头号嫌疑：一旦它把取指通路弄坏，后面的 `PreMemInit`、蜂鸣器
一个都到不了。

所以这一版把 SPI 原语与 `LogWrite` 整段用 `#if BOOTLOG_FLASH_ENABLE` 关掉，两个 API
变成 4 字节的 `ret`（`LoongsonBootLogBoot`/`LoongsonBootLogEvent` 的符号大小都是 4，
已从 `SecMain.debug` 复核）。代码留在树里，等运行在 DRAM 的阶段再接回来——
那时写 flash 不再动自己的取指通路。

### 二、蜂鸣器：只在**已经听到过**的频段里扫频

软件方波的音高取决于这段代码多快能翻转 GPIO，而 SEC 在不带 cache 的启动窗口里跑，
每次取指都是一次总线往返——**这个耗时从外部推不准**。前两次正是猜它猜错的：

| 版本 | 参数 | 结果 |
|---|---|---|
| 早先 | 半周期 0x08 | 听到 1 声 |
| v10 | 半周期 0x03 | 一声都没有（太快，落进听不见的频段） |
| 早先扫频试验 | 0x40/0x100/0x400/0x1000 | **四声都听见了**（都偏低） |

v11 据此把蜂鸣声做成**扫频**：半周期按 `0x40 → 0x80 → 0x100 → 0x200` 每 8 个半周期
换一档，四档全部取自"板上确实响过"的取值。听感是抖音、发沙，但**每一档都在能听见的
范围内**，不会整声落空。延时常量用移位算出（`0x40 << ((Half/8) & 3)`）而不是查表——
查表是一次只读数据访问，而这里唯一确定可取的只有代码本身。

判读（`Start.S` 里 `LoongsonBootBeep(N)` 的调用点）：

| 听到 | 含义 |
|---|---|
| 1 声 | SEC 跑起来了，SoC 窗口/SEC 早期初始化通过 |
| 2 声 | UART 初始化完成（控制台活着） |
| 3 声 | 时钟/PLL 设定完成 |
| 4 声 | **DDR 初始化完成**（内存起来了） |
| 5 声 | SEC 结束，交棒 PEI |
| 长鸣 | 进了设置菜单 |

### 三、这一版同时带着的两处修复（v10 起）

- `PciePhyWrite()` 的等待改成有界（`Guard=100000`）：原样照抄 PMON 的"等 PHY done 位"
  在这块板上永远等不到，固件就停在**第 1 声之后、第 2 声之前**——正好对上"1 声就没有了"。
- DDR 参数表 192 项与出厂 PMON 逐字节对齐，`$s1` 用出厂值 `0xc0a18404`（我们原先错用
  源码默认的 `0xf0a31004`）。

### 四、镜像与验证

| 项 | 值 |
|---|---|
| 真机固件卷 | `~/Downloads/CH341A/uefi_beep3.fd`，983,040 B（0xF0000，1MB 窗口内） |
| **MD5** | `3373086bec86d7a5e2a2fc56669397b7` |
| 构建 | `/root/ls2k.sh build -D QEMU_FIT=TRUE -D BOARD_MIN=TRUE -D BOOT_CRMD=0xb8`（**本轮新增**：真机必须显式给 `BOOT_CRMD=0xb8`，QEMU 侧不传、默认 `0xa8`；见下文 v16 节）|
| QEMU 闭环 | 同源码另加 `-D PREMEM_STACK_TOP=0x90040000`，QEMU 8.2 上 18 s 到 `Shell>`、串口 59,588 B、`GOP ready (1024x768-32)`、DC 寄存器 `0x60001240` 有值 ✓ |
| 烧录脚本 | `~/Downloads/CH341A/flash_beep3.sh <镜像>`（先读→比 MD5→写→回读→比 MD5） |

**烧录记录（2026-09-19 18:13）**：

| 步骤 | 结果 |
|---|---|
| 刷前读芯片（前 1MB） | MD5 `85416fae14b2b299432964c2ec4a332a`——**板上是上一版 EDK II**，不是 PMON |
| 写入 | `Erase/write done from 0 to fffff`（只写 boot1m 区） |
| 回读比对 | 前 983,040 B 与镜像**逐字节一致** ✓；`0xF0000-0x100000` 为擦除态 `0xFF` ✓；1MB 以上未被写 ✓ |

**踩坑（写下来免得再犯）**：flashrom 的 layout 模式（`-l 布局 -i 区域 -w 镜像`）**要求镜像是整片大小**，
喂给它 960 KB 的固件卷会直接报 `Image size (983040 B) doesn't match the expected size (4194304 B)`；
`-r` 读回来也是整片大小的文件。所以 `flash_beep3.sh` 现在会自动把镜像补 `0xFF` 到 4 MB 再写，
比对时也只比固件卷那一段（拿补齐后的 4 MB 整片去比回读，会把 1MB 以上的旧内容也比进去，
得出假的"不一致"）。另外之前那次 `LIBUSB_ERROR_ACCESS` 是 macOS 上 USB 驱动抢占的**偶发**问题，
与 CH341A 的 TTL/SPI 模式无关——适配器一直就是 SPI 模式（实测可直接烧）。

---

## v12（已刷入）——不再猜音高：改成"能不能听见"的判定实验

v11 上机仍然一声都没有。回头把原厂 PMON 的蜂鸣器源码挖出来对照，发现两件事：

| 项 | PMON 原厂 | 我们的 v11 |
|---|---|---|
| 半周期计数值 | **`0x2000`（8192 次迭代）** | `0x40`~`0x200`，**小了 32~128 倍** |
| 延时循环 | `addi.w` + `nop` + `bnez`（紧密三条） | `volatile UINTN` 计数（每次读写栈） |
| 何时能驱 GPIO | **先开 APB 窗口再敲 GPIO39**（`start.S:125-130` 写 APB BAR → `:302` 才 `beep_on`；出厂镜像同序：`0x1c000058-0x1c000064` 写 BAR，`0x68` 才 `bl watchdog_close`） | 与 PMON 相同：配 BAR 之后（v12 原文「PMON 在配 BAR 之前」是错的，2026-09-19 更正） |

也就是说：**过去每一次调试都是在猜一个从源码根本算不出来的量**（SEC 不带 cache 从 flash
取指，每次取指一次总线往返）。猜错的表现是"没声音"，而"代码压根没跑到"的表现**也是**
"没声音"——两者一直无法区分。这一版就是为了把这两种情况**分开**。

### 一、Start.S 里加"三声慢咔嗒"（纯汇编，不用栈、不调函数）

位置在分核之后、设栈之前，直接用未缓存别名 `0x900000001fe00500` 操作 GPIO39：

- 方向寄存器 `+0x04`：`or` 再 `xor` 清 bit7（与 PMON 的 `beep_on` 完全一致）
- 数据寄存器 `+0x14`：高电平保持 `0x4000` 次迭代，低电平 `0x8000` 次，共 3 次

**"慢"是关键**：无论迭代实际多快多慢，压电片都会给出可听的"嗒"。听到 → 复位路径在跑、
GPIO39 通、蜂鸣器好，问题在后面；听不到 → 根本不是音调的问题，别再调频率了。

### 二、`LoongsonBootBeepScale()`：六档音阶（`PreMemInit` 第一件事）

半周期从 `0x2000` 按 4 倍递减到 `0x08`（跨 1000 倍），每档 32 个半周期，档间留空隙。
**一次上电就能听出这块板的蜂鸣器在哪个频段最响**，然后把它固定成进度声的参数。

它只依赖 GPIO 寄存器块。**但「PMON 在配 BAR 之前就能访问 GPIO」是错的**：PMON 先开 APB 窗口
（`refs/pmon/Targets/ls2k/ls2k/start.S:125-130`）再响（`:302`），出厂镜像逐字节同序
（我反汇编核实 `0x1c000058-0x1c000064`）。本轮据此把**同一对写搬进 `Start.S` 的咔哒之前**
（`ApbBarConfig()` 原地不动，两处幂等；见下文 v16 节），而不是靠「PMON 也没开窗」来论证。

### 三、镜像与验证

| 项 | 值 |
|---|---|
| 真机固件卷 | `~/Downloads/CH341A/uefi_scale1.fd`，983,040 B |
| **MD5** | `9acc53af8a33db12e089ea104117c2b9` |
| QEMU 闭环 | 串口 **59,588 B**（与 v11 字节数完全相同 → 新代码没扰动启动路径）、18 s 到 `Shell>`、GOP 1024x768 ✓ |
| 烧录 | 前 983,040 B 逐字节一致 ✓（2026-09-19 18:53）；刷前回读 MD5 `10d6a278…` 正是 v11 的镜像 → 确认 v11 确实在板上跑过 |

**上机判读**（从上电开始按顺序）：

| 听到 | 结论 |
|---|---|
| 什么也没有 | 复位路径没跑到我们的代码，或 GPIO39/蜂鸣器硬件有问题 → 转串口/LED 路线，别再调音高 |
| 三声慢"嗒" | 复位路径 OK、GPIO39 OK、蜂鸣器 OK |
| 三声"嗒" + 六档音阶 | C 环境正常；**记住第几档最响**，那就是要固定的半周期 |

---

## v13（已刷入）——黑匣子：把进度**写进 flash**，不靠耳朵也不靠显示器

v12 上机仍然全无反应，于是按用户建议**回读芯片**求证。这一读纠正了两个此前的错误结论，
也找到了 flash 日志从来没写进去的**真正原因**。

### 一、回读纠正的两件事

1. **"1MB 以上是 0x00"是假象**。那是 flashrom 带 `-l 布局 -i 区域` 读取时的**填充值**；
   整片无布局读取显示，芯片 1MB 以上真实内容是 **0xFF（出厂擦除态）**。
   所以 `flash_beep3.sh` 里用带布局的回读跟"补齐到 4MB 的镜像"比对毫无意义。
2. **芯片上没有任何运行时写入痕迹**——前 1MB 是我们的固件，1MB 以上与出厂 dump 逐字节一致。
   换句话说："跑了但没留下东西"与"根本没跑"此前**根本无法区分**，这正是卡住的地方。

### 二、flash 日志写不进去的真正原因（对照 PMON `spi_w.c`）

```c
void spi_initw(void) { SPSR=0xc0; PARAM=0x10; PARAM2=0x01; SPER=0x04; SPCR=0x51; }
void spi_initr(void) { PARAM=0x17; }
```

**`PARAM` 的 bit0 是 `memory_en`：手册把它定义为「SPI flash 读使能，无效时 `csn[0]` 可由软件
控制」（表 10-8，印刷 p.105），置 0 的后果是「不能从 SPI Flash 中取指」（§10.5.3，p.108）。
「置位时控制器只服务启动窗口、完全忽略命令引擎」是本仓库自撰的说法，手册里没有**（2026-09-19
更正，出处就是本段原文；09 号对抗复核 §1）。

- `0x17` = 读时钟（memory_en=1，XIP 取指用）
- `0x10` = 写时钟（memory_en=0，`csn[0]` 交给软件）

「日志一个字节都写不进去」至少有两种**互斥**解释，当前树里两条都在、都没验证：(a) 没清
`memory_en`；(b) 只配了 `SPSR/SPER/SPCR/PARAM2`、没配够命令引擎要的寄存器
（`LoongsonBootLogLib.c:446` 的注释持这一说）。**别把其中任何一条当结论。**

**「PMON 能在运行中写 flash 是因为它的代码从片上 RAM 执行」——错**（2026-09-19 更正）：
出厂二进制把 `.data/.bss` 拷进锁定缓存，控制流却跳 `PHYS_TO_CACHED(flash 地址)`
（09 号 §2.2）。它凭什么不死目前只有三个**未证实**的候选（09 号 §2.2(d)），
不要拿这个类比给我们的代码背书。

### 三、`LoongsonBootMark()`：每过一个阶段往 flash 编一个字节

标记的地址必须同时满足三条：① 属于「上电前实测 `0xFF`」的区；② 不落在 FV / 日志 / 变量区 /
FTW 工作区 / FTW 备用区任何保留范围内；③ 不与该区已有的固定槽位格式打架。
**旧地址 `0x3B0000-0x3F0000` 三条全不满足**（2026-09-19 更正）：全在变量 FTW 区（`fdf.inc:97-99`），
且 21:17 的整片无布局回读 `readback_marks_20260919_211728.bin` 实测 `0x3B0000-0x3FFFFF` 全 `0x00`
（NOR 只能 1→0 ⇒ 往 `0x00` 编 `0xA1..0xA5` **不可能产生可见变化**，这个实验没有动态范围）。
本轮改址见下文 v16 节，唯一机制表述见 [BOOTLOG.md](BOOTLOG.md) §2。

**v16 定稿的布局：5 个标记收进 `0x36F000` 这一个 4 KB 扇区**（日志区尾部的 4 KB，
`LS2K_MARK_BASE`，见 `Include/Library/Loongson2K1000.h`；`LS2K_BOOTLOG_SIZE` 随之从
`0x10000` 收到 `0xF000`，日志不能再用这个扇区）：

| 偏移 | 写入值 | 含义（发射点） |
|---|---|---|
| `0x36F000` | `0xA1` | 复位路径跑通、DMW 生效（v15 工作树已删该发射点，`git diff` 可见） |
| `0x36F001` | `0xA2` | 进入 `PreMemInit`（C 环境建立，`Sec/PreMem/LoongsonPreMem.c`） |
| `0x36F002` | `0xA3` | UART 初始化完成（APB 路由/引脚复用生效，同上） |
| `0x36F003` | `0xA4` | 时钟/PLL 后仍在执行（v15 工作树已删） |
| `0x36F004` | `0xA5` | DDR 初始化完成（v15 工作树已删） |
| `0x36F008-0x36F00A` | `SR1/SR2/SR3` | 解除保护后回读的状态寄存器快照 |

判读方式：上电一次 → 取下芯片**整片无布局**回读 → 看这几个字节里哪些变成了 `0xA2/0xA3`。
注意 `check_marks.py` 的判读表按镜像版本自动选择：v13（= HEAD）有 5 个发射点，当前工作树
只有 2 个，**别把「5 个只读到 2 个」误报成「卡在第 3 阶段」**。
**这是第一条完全不依赖串口、显示器、耳朵的证据通道**——也正是当初要求的
"想知道进行到哪一步，就读 flash"。

（「先擦除作标记」的做法已放弃：目标扇区出厂即 `0xFF`，擦除等于什么都没做；
而往 `0x00` 上编程同样不可见。现在的规则是「**先读回确认是 `0xFF`，再编程**」。
标记在默认构建里是编译掉的——`BOOTMARK_FLASH_ENABLE=0`，要产生标记必须把这个
`#define` 改成 `1` 再构建（**不是**命令行 `-D`：EDK2 的命令行宏只做 DSC/FDF 展开，
到不了 C 代码，本轮实测 `gCommandLineDefines` 里有该宏而 CC_FLAGS 里没有），
因为它会在 XIP 期间关掉 SPI 读使能。）

### 四、镜像与验证

| 项 | 值 |
|---|---|
| 真机固件卷 | `~/Downloads/CH341A/uefi_mark2.fd`，983,040 B |
| **MD5** | `fad3a0057a41a28dd78c6e78ac702b66` |
| QEMU 闭环 | 18 s 到 `Shell>`、串口 **59,588 B**（与 v11/v12 完全一致）、GOP 1024x768 ✓ |
| 烧录 | 前 983,040 B 逐字节一致 ✓（2026-09-19 20:44）——证据：`post_1m_20260919_204427.bin` 前 983,040 B 与 `uefi_mark2.fd` 的 MD5 均为 `fad3a0057a41a28dd78c6e78ac702b66`（按 `flash_beep3.sh:42-54` 的截断比对复算）。**不要引用 `flash_1m.sh` 的比对**，它恒报不一致（见「烧写与回读」节） |

---

## v16（本轮修复）——六领域审查后落地

> **状态：代码已改；真机参数与 QEMU 参数两套构建都已编出产物并核对反汇编；QEMU 8.2 闭环已重跑
> （到 `Shell>`）；真机未验证。** 改动来自 2026-09-19 的对抗复核（`docs/understanding/08..10`）
> 与六领域源码审查。版本号以镜像 banner 为准。**本节的修复集 = banner `[v16]`**
> （`Sec/PreMem/LoongsonPreMem.c:641`；在此之前工作树自报 v15，那一版从未烧入芯片；
> 芯片里那份是 v13 = `0606bdc`）。banner 本轮由 `[v15]` 提到 `[v16]`，理由见
> `out/CHANGES.md`：它是这块板唯一的带内版本标识，串口上读到 `v15` 就说明烧的不是这一版。

### 一、CRMD：真机 `0xb8`，QEMU `0xa8`（构建开关）

- v7（`c76951b`，真机记载「启动正常」）与静默镜像的入口逐条比对，**只差** `Start.S` 的
  `li.w $t0, 0xa8` 这一处立即数（10 号 §6）；
- `0xa8` 是 2026-09 为迁就 QEMU 改的：QEMU 在 `CRMD.DA=1 && PG=0` 时直接短路、不查 DMW
  （`qemu-src/target/loongarch/tcg/tlb_helper.c:195-203`），而 `0xb8` 才是 v7 在真机上验证过的值；
- 改法：新增 `BOOT_CRMD` 构建开关（`Loongson2K1000Pkg.fdf.inc` 定义 + `Loongson2K1000Pkg.dsc`
  的 `PP_FLAGS` 下发 + `Start.S` 的 `#ifndef` 兜底），默认随 `QEMU_FIT` 推导：
  **`QEMU_FIT=TRUE` → `0xa8`，其余构建 → `0xb8`**；命令行 `-D BOOT_CRMD=...` 覆盖一切；
- **真机镜像必须显式给 `-D BOOT_CRMD=0xb8`**（真机镜像本身也是 `QEMU_FIT=TRUE`——那是
  `FVMAIN_SIZE` 能塞进 1MB 窗口的原因；少给这一项就会拿到 0xa8，也就是本次故障的形态）。
  实测命令与产物：

  | 构建 | 命令 | UEFI.fd | 入口反汇编 |
  |---|---|---|---|
  | 真机 | `/root/ls2k.sh build -D QEMU_FIT=TRUE -D BOARD_MIN=TRUE -D BOOT_CRMD=0xb8` | 983,040 B，MD5 `021e3c81fcef71c79f8b07fc2f16279a` | FD `0x2028`: `li.w $t0, 0xb8`；`$sp = 0x1c040000` |
  | QEMU | 同上再加 `-D PREMEM_STACK_TOP=0x90040000 -D BOOT_CRMD=0xa8` | 983,040 B，MD5 `2f0dea612e0db047f082862ee95c48b3` | FD `0x2028`: `li.w $t0, 0xa8`；`$sp = 0x9003fff8` |

  `SecMain/GNUmakefile` 的 `PP_FLAGS` 逐字包含 `-D BOOT_CRMD=0xb8` / `-D BOOT_CRMD=0xa8` ⇒ 开关确实到达
  `Start.S` 的预处理步骤。
- **判读**：若这一条是静默的原因，板子应恢复 v7 的「上电闪一下、正常进 Boot」；仍静默 ⇒ CRMD 无罪。

### 二、APB 窗口前移到咔哒之前

- 唯一被真机证明能响的两份配置都是「先开 APB 窗口，再敲 GPIO39」：`tools/stub_beep.S:6-13`
  （用户听到过哒声）与出厂 PMON（`refs/pmon/Targets/ls2k/ls2k/start.S:125-130` 开窗 → `:302` `beep_on`；
  出厂镜像 `0x1c000058-0x1c000064` 写 BAR、`0x68` 才 `bl watchdog_close`，我反汇编核实）；
- 改法：把**同一对写**搬进 `Start.S` 的咔哒块之前（`ApbBarConfig()` 原地保留，两处幂等），
  并改掉 `Start.S` 里「PMON does it before it configures the APB BAR」的注释——那句与 PMON
  源码和出厂二进制都不符（08 号 §4.2、10 号 §7.3）。反汇编实测：FD `0x2040-0x2060` 是这 6 条
  APB 写，`0x2064` 起才是 GPIO39 咔哒块。

### 三、UART 复用：寄存器是 `0x1FE00428`，不是 `0x1FE00420`

- 手册 §5.2 / 表 5-3（印刷 p.36-37）：**通用配置寄存器 1，地址 `0x1FE00428`**，
  `uart0_enable = bits[3:0]`，缺省 `0x1`（4'b0001 = 8 线模式，仅 uart0）；`4'b0011` = 4 线模式（uart0+uart3）；
  `4'b1111` = 2 线模式（uart0+uart3+uart4+uart5）；
- 手册 §5.1 / 表 5-2：`0x1FE00420` 的 bit0-3 是 `gmac_coherence_en`、`gmac0/1_sdb_flowctrl`、`gmac1_sel`，
  bit4 `hda_sel`、bit6 `i2s_sel`、bit7 `lio_sel`、bit8 `sata_sel`——**这里面没有 uart0_enable**；
- 出厂 PMON 的 `|= 0x3FD19` 确实写在 `0x1FE00420`（反汇编出厂镜像 `0x1c0015f4-0x1c001610`），
  与 UART3 无关；出厂运行态真正接出 UART3 的是 `0x1FE00428 |= 0xf`（出厂源码
  `Targets/ls2k/ls2k/tgt_machdep.c:361/:457`，二进制载荷 `0xa2a58`/`0xa3800`）；
- 改法：`UartPinMuxInit()` 保留 `0x420` 的 `0x3FD19` 原样写入，**新增** `0x1FE00428[3:0] |= 0xF` 的读改写；
- **判读**：8/10 出字 ⇒ 这条是「TTL 口从来没工作」的原因之一；8/10 仍无字而 59/60 有字 ⇒ 复用位不是瓶颈。
  注意本轮**没有**验证「写 0x420 的低 4 位会打掉 RS232」那条旧观察（与手册表 2-22 冲突），
  它需要一次真机 A/B，注释里已写明。

### 四、标记改址 + 无界等待改有界

- **标记**：5 个标记收进 `0x36F000` 一个 4 KB 扇区（`LS2K_MARK_BASE`，日志区尾部，日志缩到
  60KB = `LS2K_BOOTLOG_SIZE 0xF000`）；**固件不再擦除**（原来每次标记都先擦 4KB，芯片忙几十毫秒，
  而这段时间 `memory_en=0`、手册 §10.5.3 明写不能从 SPI Flash 取指）；标记字节 + SR1/SR2/SR3
  快照由**一次页编程**写下；越界地址或码不匹配一律拒绝（旧地址 `0x3B0000-0x3F0000` 全在变量
  FTW 区内）。函数默认编译关闭（`BOOTMARK_FLASH_ENABLE=0`，要开就改库里的 `#define`——
  命令行 `-D` 到不了 C 代码，实测）。本轮验证：把该 `#define` 临时改成 1 后 SEC 模块以
  `-Werror` 零告警编过，`LoongsonBootMark` 从 4 字节 `ret` 变为 660 字节，且
  `BootMarkSend/ReadSrReg/WaitBusy/Wren` 都在符号表里；随后已还原（文件 MD5 回到
  `918dc1e03e82b825eb746b0a5ff28885`）。
- **有界等待**（都只在真机路径上跑）：`memdebug.S` 的 `mm_tgt_putchar`、`PmonPreSerial.S` 的
  `tgt_putchar`/`initserial_later`、`lsmc_config_param.S` 的 `wait_dram_init`、
  `loongson3C_ddr3_leveling.S` 的 `wait_dram_init_done` —— 原先任何一个等不到 UART/控制器
  就永久自旋，症状与「三声之后什么都没有」完全一致。

### 五、flash 日志（唯一机制与当前状态）

见 [BOOTLOG.md](BOOTLOG.md) §2。关键一条：当前板级构建 `BOOTLOG_FLASH_ENABLE=0`
（`Library/LoongsonBootLogLib/LoongsonBootLogLib.c:130-132`），**本轮镜像不会在 `0x360000`
留下任何字节**，别把「日志区是空的」当成「固件没跑到」。

### 六、QEMU 闭环（本轮实测，QEMU 8.2）

同源码只差 `-D PREMEM_STACK_TOP=0x90040000 -D BOOT_CRMD=0xa8`，装入 `-M ls2k`：

```
--- serial: 59877 bytes ---
=== LS2K1000LA EDK2 SEC [v16] ===
APB BAR, pin mux, watchdog: done
CFG0=0x0003FD19 CFG1=0x0000000F LSR0=0x60 LSR3=0x60
first beep done
flash mark A2 compiled out (BOOTMARK_FLASH_ENABLE=0)
buzzer scale played
flash mark A3 compiled out (BOOTMARK_FLASH_ENABLE=0)
PCIe early config...
PCIe early config done
SEC stage finished, clock stage next
...
Soft CLK SEL adjust begin / Start Init Memory, wait a while......
...
GOP ready (1024x768-32)
Shell>
```

`[poll] Shell> at 18s`（v15 那次也是 18s）；串口日志 `/qemu/out/s_v16final.log`（59,877 B）
——**这段是 2026-09-20 在最终版源码上重跑并逐行摘录的**，不是转抄。第三行是「第一行自描述」：
`CFG1` 的低半字节证明复用寄存器写入生效（0x1 = 没写进去），两个 `LSR` 回读把「控制器在」与
「这个口根本没被译码」分开。标记那两行本文由「written」改成「compiled out」：默认构建
`BOOTMARK_FLASH_ENABLE=0`，原来那行会在什么都没写的情况下断言"已写入"。

### 七、烧录与校验（唯一可引用的证据）

```bash
cd ~/Downloads/CH341A
./flash_beep3.sh <镜像.fd>
```

- 比对逻辑在 `flash_beep3.sh:42-54`（把回读截断到镜像长度再比）；`flash_1m.sh` 原先的比对恒假，
  本轮已按同一写法修正（并会把镜像补 `0xFF` 到整片再写，规避 flashrom 对布局写要求整片大小的限制）。
- **下次上机前先跑**（无布局整片读，确认标记扇区是 `0xFF`）：

```bash
~/.local/opt/flashrom/sbin/flashrom -p ch341a_spi -c "W25Q32BV/W25Q32CV/W25Q32DV" -r /tmp/chip.bin --noverify-all
python3 ~/Downloads/CH341A/check_marks.py /tmp/chip.bin <镜像.fd>
```

本轮**没有**接编程器、没有上电：上述命令未执行（CH341A 不在线）。

---

## v25/v26（2026-09-23）——无声重查：发声器缩小 94 倍的盲区

v25（`uefi-v25-stack-cache.fd`，MD5 `62dfb3a9a299dcdac7685467ba39b68d`）上机全无声。
重新分组排查（详见 docs/understanding/12-silence-analysis-v25.md）找到 **方向性反转**：

- v22-v25 四版入口在第一声之前**逐字节相同**（实测 diff：v22==v25 至 0x2051）；
- v17 能听见的"入口 1 声"是内联点击块（半周期 0x4000/0x8000 次），v22 起换成的
  `LoongsonBeepRaw` 半周期只有 0xaa=170 次——**短 94 倍**；
- 因此 **「v22-v25 全无声」与「执行正常但声音太短没听到」不可区分**——死点分析此前
  一直在错误的前提下进行。

同时修掉 v24 引入的死循环（`bl 2f` 后 `addi.d $t0,$ra,0` 使 jirl 跳回自身——
反汇编 `0x20b8-0x20c8` 实锤），v25 已改回原地写 0xb8。

**修复处方**（12 号 §3）：F1 蜂鸣 0xaa→0x2000（已做=v26）；F2 删非页对齐 EENTRY 死代码；
F3 touch walk 先写后读；F4 栈归宿等 E2 裁决。**实验序列**（12 号 §4）：E0 烧回 v17 对照 →
E1 数声定位死点到 5 个互斥区间 → E2-E5 条件触发。

**新文档**：`docs/understanding/11-pmon-baseline-annotated.md`——出厂 PMON 干净启动日志
（46,954B，`~/Downloads/CH341A/PMON-baseline-clean.log`）逐行拆解 + 29 项移植版对拍点清单；
`12-silence-analysis-v25.md` 如上。

| 项 | v26 |
|---|---|
| 镜像 | `out/uefi-v26-beep2000.fd` |
| MD5 | `85e4eb1a3ae59f26e921517fc1c7bdf6` |
| 变更 | = v25 + 蜂鸣半周期 0xaa→0x2000（2 处），其余不动 |
