# 教育派蜂鸣器增强与五档听音

2026-12-12 · LS2K1000LA · GPIO39

**怎样判断能否更响**　能进这套教育派 UEFI 时，先用 U 盘比较五个音高，无需更新固件。实板若有一档明显更响，后续就可以把整段提示音集中在那一档。如果都偏弱，单靠延长发声只能让提示更容易察觉，下一步需核对器件型号、驱动级和供电。当前没有实板声压数据。

## U 盘听音

1. 将 `BuzzerCheck-USB.zip` 解压到空 FAT32 U 盘根目录，确认文件为 `EFI/BOOT/BOOTLOONGARCH64.EFI`。在教育派启动菜单选该 U 盘一次即可。如果从 UEFI Shell 启动，也可直接运行解压出的 EFI 文件。
2. 启动提示音结束后，从屏幕出现 `TONE 1/5` 开始计数。在同一位置比较 ① 2000、② 2400、③ 2700、④ 3000、⑤ 4000 Hz。各档目标 200 ms，每档前停 800 ms。记录最响的编号，跳过启动时的一短一长。
3. `BUZZER DONE` 表示程序完成五次 GPIO 输出。工具随后返回，不保存设置。`BUZZER SKIPPED` 提示检查 SDIO 复用和恒频计数器。设备树缺失或根节点不含 `loongson,ls2k1000-edu` 时应用拒绝操作。不能进入 UEFI 的板子无法用这个工具测试早期启动。

## 改了什么

[龙芯用户手册第 13 章](https://www.loongson.cn/uploads/images/2022090113542571398.%E9%BE%99%E8%8A%AF2K1000LA%E5%A4%84%E7%90%86%E5%99%A8%E7%94%A8%E6%88%B7%E6%89%8B%E5%86%8C.pdf#page=134)给出了 GPIO 输出使能和高低电平控制，在这些寄存器里没有找到音量增益设置。本版保持 GPIO 电压配置，目标占空比为 50%。[PUI Audio 驱动说明](https://puiaudio.com/resource/overview-drive-circuits-for-electromechanical-transducers/)建议外激式电磁换能器在谐振点附近以 50% 占空比的方波驱动。实物型号未知，保留原有 2 kHz，再试 [JC-BUZ6636-P01 的 2.7 kHz](https://jiachuan-elec.com/en/products/jc-buz6636-p01/) 和 [CMT-6736-80T 的 3 kHz](https://www.mouser.com/datasheet/2/670/cmt-6736-80t-1627838.pdf)。两款器件只用于选择候选频率。

| 触发点 | 新版目标节奏 | 含义 |
|---|---|---|
| 复位时，UART 之前 | 一短，200 ms | 主核到达发声入口，尚未执行 DDR 初始化 |
| 进入 BDS | 一长，400 ms | 已进入启动管理器，后续显示和系统启动仍可能失败 |
| 早期致命错误 | 先静音 320 ms，再两短 | 核心或内存 PLL、DDR 或临时栈等失败，用串口区分 |
| 早期异常 | 先静音 320 ms，再三短 | 已进入早期异常处理，嵌套异常直接停机 |

**数整声，音高变化算同一声。** 每短声连续经过 2 kHz 64 ms、2.7 kHz 80 ms、3 kHz 56 ms，共 512 个周期。长声各段加倍。相邻短声之间额外拉低 192 ms。相比 `44808c7`，后续短声从 64 ms 延长到 200 ms，长声从 192 ms 延长到 400 ms。首声原用 128 周期的固定循环延时，实板时长未知。新首声在计时正常时改为 200 ms，串口首条横幅会等它结束再输出。

`LoongsonBeepPmon.S` 保持无栈实现。启动和听音共用同一段 GPIO 驱动。若 SDIO 已占用引脚则不写 GPIO。计时正常时在低电平切换音高并以低电平结束。启动时 CPUCFG 计时参数失效会退回每半周期 8192 次循环，短、长声分别为 128、384 周期。轮询中途超时也会改用计数延时，实际音高和时长可能变化。独立听音应用遇到计时异常会返回失败，中途超时会先拉低引脚。

## 已验证的范围

- LoongsonLab `ls2k` 双核 2 GiB 模型，DEBUG、RELEASE 各 21 项通过。按实际指令核对 GPIO39 方向、相邻位、电平交替、计时参数和末次拉低。覆盖复位、BDS、PLL、DDR、坏栈、异常、嵌套异常、SDIO 占用、越界参数和计时异常。五档各捕获 400、480、540、600、800 个完整周期。
- 无调试断点的 USB 启动测试在上一版 `44808c7` RELEASE 和本版两种配置均输出五个唯一的档位标签及 `BUZZER DONE`。应用独立构建，固件不会自动增加五档听音流程。
- 14 组回归通过，包括固件结构、早期内存、每种配置两轮 1960 MiB 读写、跨重启变量、显示 I²C 和 Linux 启动。组合模拟到达 Buildroot、OpenWrt、Debian 安装器和 Alpine 的检查点。OpenWrt 仍报告 `SPI0 unbound`。
- 模拟器核对的是指令、目标计时和写入序列。总线开销和中断会改变实板波形。WAV 仅供比较音高和节奏，不能据此判断板载蜂鸣器的谐振点或声压。没有刷写实体板。

## 文件与复测

**`UEFI.fd` 和 `UEFI.DEBUG.fd` 均为 `0x360000` 字节的程序区，不能当作 W25Q32 的 4 MiB 整片镜像。** 听音只用 U 盘包。`buzzer-check.img.gz` 是供模拟器挂载的 FAT 磁盘。

| 文件 | SHA-256 |
|---|---|
| `UEFI.fd` | `f474a79e920c87cd52726d9a3005b235fd1ab6a4904e5edef313d4d2de750257` |
| `UEFI.DEBUG.fd` | `20664d4f68acf2c5969ff1e1abd688c7e980732af2d1882dc7c8a3c819911688` |
| `BuzzerCheck.efi` | `0581aa20531e70e0cdedc55a5f185b8aae33baea0aafee8b256aff48f1c1b8ad` |

EDK II `73bff006`，ModernSetupPkg `d4d98777`，LVGL `0b1ea312`，龙芯 GCC 14.2.0。使用 `TZ=Asia/Shanghai`、`SOURCE_DATE_EPOCH=1797055733`，在相同路径复建上述三份二进制，逐字节一致。在已准备好的 EDK II 环境中单独构建应用可用以下命令。

```bash
pkg=Platform/Loongson/Loongson2K1000Pkg
build -t GCC -a LOONGARCH64 -b RELEASE -D LS2K_BUZZER_TEST=TRUE \
  -p "$pkg/Loongson2K1000Pkg.dsc" -m "$pkg/Tests/BuzzerCheck/BuzzerCheck.inf"
```

在交付目录中操作。`LS2K_QEMU` 指向支持 `-M ls2k` 的板级模拟器，`GCC_LOONGARCH64_PREFIX` 为交叉工具链前缀，可包含绝对路径。DEBUG 复测需同时替换 FD 和符号文件。

```bash
out="$PWD"
run=$(mktemp -d)
disk="$run/buzzer.img"
gzip -cd "$out/buzzer-check.img.gz" > "$disk"
python3 -B "$out/replay/scripts/test-buzzer.py" \
  --firmware "$out/UEFI.fd" --symbols "$out/symbols/SecMain.RELEASE.debug" \
  --qemu "$LS2K_QEMU" --objdump "${GCC_LOONGARCH64_PREFIX}objdump" \
  --probe-disk "$disk" --output "$run/capture"
```
