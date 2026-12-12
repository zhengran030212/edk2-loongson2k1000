# 教育派 LS2K1000LA 蜂鸣器复测

> 本文记录历史版本 `44808c7`。当前的音高、时长、镜像和 U 盘测试见[蜂鸣器增强与五档听音](BUZZER-PITCH.md)。

2026-12-12 · 板级 EDK II · LoongsonLab ls2k 双核模型

**GPIO39 的选择与两份同板型 PMON 一致。** 上一版在早期异常时只输出两个方波周期，报错声之间又缺少明确的低电平停顿。新版已在模拟器逐次核对 GPIO 写入。板上是否能听见、音量和实际频率仍要通过实物确认。

## 怎样听

| 观察到的节奏 | 对应位置 | 可以推断什么 |
|---|---|---|
| 上电一短声 | SEC 开启 APB 并关闭外部看门狗后，初始化 UART 之前 | 主核已走到蜂鸣器入口，尚未开始 PLL 与 DDR 初始化 |
| 随后出现一长声 | 启动管理器开始执行，配置控制台之前 | 已通过早期初始化并进入 BDS。屏幕、启动盘和操作系统仍可能有独立问题 |
| 停顿后两短声 | `PreMemHalt` | 核心或内存 PLL、DDR 初始化或训练、位宽、读回、临时栈等致命错误共用此路径。看最后一条串口错误区分原因 |
| 停顿后三短声 | `PreMemExceptionHandler` | 进入早期异常向量。嵌套异常直接停机 |
| 只有首声 | 首声后再无可辨识的提示 | 暂时无法定位。可核对 UART0 或 UART3 是否有冷启动标记及 DDR 读回信息 |
| 完全无声 | 可能尚未到发声点，也可能引脚被占用或驱动未产生可听声 | 单凭无声无法判定主核、DDR 或蜂鸣器故障 |

两短声、三短声均单独计数，不含上电首声。发生得很早的异常也可能没有首声。连续重复单声可结合串口横幅是否重复判断有没有复位循环。像素 PLL 的可恢复超时允许继续启动，不走两短声停机路径。串口配置为 `115200 8N1`，首条横幅是 `LS2K1000LA SEC: cold reset, before DDR`。

## 对照依据

- [龙芯 2K1000LA 处理器用户手册](https://www.loongson.cn/uploads/images/2022090113542571398.%E9%BE%99%E8%8A%AF2K1000LA%E5%A4%84%E7%90%86%E5%99%A8%E7%94%A8%E6%88%B7%E6%89%8B%E5%86%8C.pdf#page=134) 的表 13-1 至 13-3 给出输出使能和锁存寄存器。GPIO39 位于高 32 位字的 bit 7。`0x1fe00504` 清该位为输出，`0x1fe00514` 控制电平。表 2-28、5-2 标明 GPIO39 与 SDIO_DATA3 共用，`0x1fe00420` 的 bit 20 选择 SDIO。
- [教育派配置](https://github.com/loongson-community/pmon-ls2k1000la/blob/41760e8f600fd5cbdd3f34499b19c76e143e5380/Targets/ls2k/conf/ls2k_gypi#L343) 选用 GPIO39，HS0636 选项被注释。[PMON 启动汇编](https://github.com/loongson-community/pmon-ls2k1000la/blob/41760e8f600fd5cbdd3f34499b19c76e143e5380/Targets/ls2k/ls2k/start.S#L298) 同时包含方波与持续高电平两条路径。实际选择以对应的二进制和执行记录为准。
- 模拟复测的两份公开镜像内嵌板名都是 `loongson,LS2K1000_PAI_UDB_V1_5`。二者在镜像偏移 `0x19c` 调用 `0x11e0`，这里再调用下表中的方波函数。两版的发声和关闭函数连续 176 字节一致。实际观察到先低后高重复 128 次，每半周期的内循环为 `0x2000` 次。该函数返回后还有 GPIO36 复位操作，最后数据字为 `0x10`，其中 GPIO39 已为低。本次没有移植 GPIO36 复位。这两份公开镜像无法确认实物上蜂鸣器的具体型号，也无法还原已删除的板主整片备份。

| 对照件 | 发声 / 关闭偏移 | SHA-256 |
|---|---|---|
| [教学包 PMON 5.0.2](https://github.com/LoongsonLab/2k1000-materials/releases/tag/qemu-static-20240126) | `0x6ac8 / 0x6b50` | `65837159d850ba0972110d66077ef79f4174d6628e39f70cfe9b0ee305981456` |
| [社区 PMON 5.0.3](https://github.com/loongson-community/pmon-ls2k1000la/blob/41760e8f600fd5cbdd3f34499b19c76e143e5380/zloader/gzrom-dtb.bin) | `0x6d68 / 0x6df0` | `90c03c380f446efc8967eeb28d2c4a6ff814874a7578eb003b7e16b56d6777f3` |
| 前版 EDK II RELEASE `f0564154` | `0x9b8c` | `6cafae9ff37944978ad226789e340e1a959eb4f30addfd114ee6b4674944c70e` |

## 改动与复测

| 检查项 | 上一版 | 本次 |
|---|---|---|
| 首声 | UART 横幅输出 40 字节之后才触发 | 提前至 UART 初始化之前，仍用 128 周期和每半周期 8192 次延时循环 |
| 早期异常 | 只写出高、低、高、低，可能只听到一声轻响 | 无栈发出 3 × 128 周期，再进入停机循环。异常期间再次触发 BREAK 会直接进入停机循环 |
| 致命错误 | 每段最后一次拉高后用指令延时，未显式留低电平间隔 | 先低电平等待约 256 ms，再输出两段，各 128 周期，段间额外低电平约 128 ms |
| 启动管理器 | 以三段短音代替长音，固定循环在变频和 RAM 执行后无法保证音高 | 单段 384 周期，目标约 192 ms。实际抓到 RAM 中的调用和 768 次电平切换 |
| 引脚和参数 | 无复用保护，计数 0 减 1 后可能长时间循环 | 先清输出锁存再使能，逐次读改写保留其余位。若 SDIO 已占用，跳过发声。只接受 1 至 9，其他计数直接返回 |
| 计时异常 | 依赖取指和核心时钟 | 检查计数器能力、分频和推导频率，轮询设置上限。异常时回退到有限次循环，末尾拉低 |

后续音段以 [LoongArch 恒频计数器和 CPUCFG](https://loongson.github.io/LoongArch-Documentation/LoongArch-Vol1-EN.html) 为时基。模型报告 100 MHz，目标半周期 25,000 tick，即约 250 µs。目标频率 2 kHz，短声约 64 ms。这里选择 2 kHz 用于区分节奏，器件谐振频率未知。GPIO 访问、指令和中断会延长实际时间。首声及计时回退沿用循环延时，无法从模型推导其实板音高。板级设备树启用了四线 MMC，蜂鸣器代码不会抢占已选择的 SDIO 引脚组。

### 复跑方法

在板级源码根目录使用 Python 3.11 或更高版本、LoongsonLab 2024-01-26 的 ls2k 模型、匹配的交叉 objdump 和本次构建的 SEC 符号文件。`out` 指向交付目录。每次运行提供一个新的日志目录。脚本在临时目录中模拟 SPI 芯片，退出时销毁副本。

~~~bash
export PYTHONDONTWRITEBYTECODE=1
for t in RELEASE DEBUG; do
  fd="$out/UEFI.fd"
  if [ "$t" = DEBUG ]; then fd="$out/UEFI.DEBUG.fd"; fi
  python3 scripts/test-buzzer.py --qemu "$LS2K_QEMU" --firmware "$fd" \
    --symbols "$out/symbols/SecMain.$t.debug" --objdump "${GCC_LOONGARCH64_PREFIX}objdump" \
    --output "$out/retest-$t"
done
~~~

两版各通过 14 项检查。测试在 `st.w` 执行前读取指令、目的地址和待写值，再单步执行。BDS 中运行的蜂鸣器代码与 FD 内的相同例程逐字节核对。对每个音段检查计数、交替电平、前导及间隔的等待次数，确认末次拉低后返回。复位和 PLL/DDR 超时用非缓存映射，临时栈失败与本模型 BDS 用直接地址。真实时间不取自调试器停顿或宿主时间戳。

错误注入通过更改模拟 CPU 的采样结果、剩余轮询预算和 PC 完成。异常使用固件自带的 BREAK 指令。对 SDIO 选择和相邻引脚的检查在模拟读取后注入寄存器值。计数器停走测试把高电平期间最后一次轮询设成未到期。以上覆盖了软件分支，未测量实物复用、电平、计时器故障或声音。

## 构建与回归

两版均为 `0x360000` 字节的程序区，未包含末尾 640 KiB 诊断区、变量和容错区。**不可当作 4 MiB 整片备份覆盖写入。** 在相同路径复建，两次产物逐字节一致。DDR 调用现在位于镜像偏移 `0x2124`，指令字 `543dc400`，返回点为 `0x2128`。组合测试脚本保留之前的镜像映射，新增这两版首个 1 MiB 的哈希。

| 构建 | 文件 | SHA-256 |
|---|---|---|
| RELEASE | `UEFI.fd` | `1801af827b0a6c0b57f32e2ea0e39605779b9cb2edbe6919f42e719314c2926d` |
| DEBUG | `UEFI.DEBUG.fd` | `200bcc7d25159a1e6d9c5236e965b678c23990827b148d54f43b8824e63737ab` |

EDK II `73bff006`、ModernSetupPkg `d4d98777`、LVGL `0b1ea312`、GCC 14.2.0。沿用 `TZ=Asia/Shanghai` 和 `SOURCE_DATE_EPOCH=1797055733`。两版通过固件结构检查、DDR 故障注入、各两轮 1960 MiB EFI 内存读写及变量跨冷启动验证。DEBUG 通过显示 I²C 三种场景。RELEASE 在厂商模型直接启动 Buildroot，组合模型另通过 Buildroot、Debian 安装器、Alpine 和 OpenWrt 启动测试。组合测试在 DDR 返回点核对寄存器和 2 GiB 模拟内存，随后由另一 CPU 模型接续。OpenWrt 的 SPI0 仍未绑定。

本次没有连接实体教育派串口或编程器，也没有刷写芯片。若后续排查完全无声，应把 UART0 或 UART3 的上电记录与 GPIO39 波形对齐。如果 GPIO39 有方波但听不到声音，再结合该板原理图核对驱动级、供电和器件。若已出现冷启动横幅但没有方波，优先核对复用和输出使能。无横幅也无方波时，仍需核对复位入口和早期总线状态。
