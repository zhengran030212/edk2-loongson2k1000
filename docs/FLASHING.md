# 教育派 W25Q32 程序区与读回

当前默认 `UEFI.fd` 是待实机验证的板级镜像。该板的原厂整片备份已删除。当前芯片内容即使无法开机，仍可能保留板级数据，保存的回读可以恢复到本次实验之前的状态。

| 芯片偏移，结束地址不含在内 | 用途 |
|---|---|
| `0x000000–0x100000` | 复位窗口，含 SEC、PEI、DTB 和 SPI 加载模块 |
| `0x100000–0x360000` | 通过 SPI 命令读入 DDR 的 DXE 容器 |
| `0x360000–0x36F000` | 历史进度日志区 |
| `0x36F000–0x370000` | 历史诊断标记扇区 |
| `0x370000–0x3B0000` | UEFI 变量 |
| `0x3B0000–0x3C0000` | 容错写工作区 |
| `0x3C0000–0x400000` | 容错写备用区 |

## 保存当前芯片

实体实验需先确认板型、芯片料号、供电和编程器接线。用合适的编程器独立读取两次，各得到 `0x400000` 字节，比较整片 SHA-256 并保存一致的原读件。公开的 `PAI_UDB_V1_5` PMON 可作模拟器对照，和这块板已删除备份的型号、哈希对应关系见[复核记录](REVIEW.md)。

## 默认板级镜像的写入范围

完整程序区为 `[0, 0x360000)`。只写前 1 MiB 会留下旧的 DXE 卷。若编程器仅支持整片操作，用本次板上读件的最后 `0xA0000` 字节拼接在新程序区后。核对拼接件大小为 4 MiB，尾部与原读件完全一致。下列命令只生成文件，可在构建机上离线使用。

```bash
python3 tools/check_board_image.py UEFI.fd
python3 - UEFI.fd current-chip.bin candidate-chip.bin <<'PY'
from pathlib import Path
import sys

firmware, current, output = map(Path, sys.argv[1:])
program, chip = firmware.read_bytes(), current.read_bytes()
if len(program) != 0x360000 or len(chip) != 0x400000:
    raise SystemExit("unexpected input geometry")
with output.open("xb") as f:
    f.write(program + chip[len(program):])
PY
sha256sum UEFI.fd current-chip.bin candidate-chip.bin
```

实际写入后，用独立整片读回与 `candidate-chip.bin` 逐字节比较。老测试脚本、`QEMU_FIT` 镜像和全 `0xFF` 的模拟器变量区各有不同用途。

## 观察冷启动

上电前开始采集匹配电平的串口，参数为 `115200 8N1`。复位标记输出到 UART0 与 UART3。记录中依次查找 `cold reset, before DDR`、`DDR returned, entering C`、`read DXE FV from SPI`，最后在 `Shell>` 执行一条能产生独立回显的命令。另行记录 HDMI 是否出图、断电后变量是否可读以及实际启动介质。默认镜像关闭早期 NOR 进度日志。[历史日志格式](BOOTLOG.md)
