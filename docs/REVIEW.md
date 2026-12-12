# 教育派固件复核 · 2026-12-12

这里保留首轮发布件的复核结果。后续 ModernSetupPkg 固件的复位修订、中文界面和跨冷启动验证见[图形设置移植记录](MODERN-SETUP.md)。

板主反馈现有发布镜像均未能让这块教育派开机。以 `f178f24` 为基线，在 MS-A2 上用龙芯的 `ls2k` 模拟器复现了无串口输出。修订后，同一机型能从完整 SPI 固件冷启动，打开中文设置，从 USB 启动盘进入 LoongArch64 Buildroot。实体板暂未接入。

## 从哪里停止启动

| 优先级 | 基线中的问题 | 修订与复核 |
|---|---|---|
| P0 | SEC 在 DDR 初始化完成前使用 DDR 栈，复位路径还访问 NOR 诊断区 | 用汇编寄存器执行最早期串口、时钟和 DDR 流程，暂驻 AP。DDR 返回后在栈位置做读写检查，再进入 C。串口捕获到了复位、DDR 返回和 PEI 标记 |
| P0 | 完整 RELEASE 将压缩 DXE 放入复位映射中的单一 FV。实际数据用到 `0x153ad8`，超出 1 MiB XIP 窗口 | 首卷只含启动所需模块。PEIM 在 DDR 执行，通过 SPI 指令读取偏移 `0x100000` 的次卷，再由 PEI 解压并调度该卷中的 DXE Core。默认程序区长度仍为 `0x360000` |
| P0 | 板级 DXE 使用的通用 TLB 回填依赖模型缺少的页表遍历指令 | 板级回填用普通加载遍历页表并处理大页。通用 `virt` 继续使用上游 MMU 库。两个目标分别启动至 Shell |
| P1 | PCI 配置地址和资源窗口选择影响 USB 控制器。设置驱动提交 HII 时缺少设备路径，会触发 DEBUG 断言 | 修复总线号、扩展寄存器编码和 I/O 地址换算，将 BAR 分配到可译码范围，向 HII 注册真实设备路径。EDK II 通过 PCI/USB 发现 GPT，自动加载 EFI 内核 |
| P1 | 串口 Poll 提前消费输入。设置变量和显示缓冲的生命周期不足，影响重启或 OS 接管 | Poll 只查 LSR。变量由 SPI 后端写入 NOR 并同步 DDR 工作副本。两次独立冷启动验证了写入与读回。显示驱动保留 OS 接管的帧缓冲并镜像串口 |
| P1 | 固件自定义的设备树 GUID 与 UEFI 标准值不同，Linux 无法据此取得板级 DTB | 引用 EDK II 的 `gFdtTableGuid`。Linux 日志能看到 `FDTPTR`，登录后可读到 `Loongson-2K1000LA Education Board` |

参考资料见[龙芯 2K1000LA 手册](https://www.loongson.cn/uploads/images/2022090113542571398.%E9%BE%99%E8%8A%AF2K1000LA%E5%A4%84%E7%90%86%E5%99%A8%E7%94%A8%E6%88%B7%E6%89%8B%E5%86%8C.pdf)、[LoongArch 卷一](https://loongson.github.io/LoongArch-Documentation/LoongArch-Vol1-EN.html) 和[板级模拟器发布页](https://github.com/LoongsonLab/2k1000-materials/releases/tag/qemu-static-20240126)。

## 复测结果

| 对象 | 观察 |
|---|---|
| 基线板级 RELEASE | 同一 `ls2k` 机型启动 25 秒，未看到客户机串口输出。公开 PMON 在该机型能到 `PMON>` |
| 修订后的板级 DEBUG / RELEASE | 从 SPI 启动到 Shell，串口命令返回随机标记。终止模拟器、重新启动同一份临时芯片后标记仍在，程序区与诊断扇区逐字节一致 |
| 通用 `virt` DEBUG / RELEASE | 各自配对的代码和变量模板可启动，Shell 成功执行命令 |
| 中文设置 | 在板级模拟器发送 F3，BDS 选中 Boot0001。QEMU 的 1024×768 显示输出与读出的 GOP 帧缓冲像素一致。键盘方向键和回车成功切换页面。[首页](img/ls2k-setup-system.png) · [主频页](img/ls2k-setup-clock.png) |
| Linux | EDK II 自动从可移动 EFI 路径加载 Linux 6.12.62。测试登录 Buildroot 2025.08.1 并校验发行版、架构、EFI sysfs、教育派 DTB 和现场生成的标记。[构建与启动](../README.md#buildroot-启动盘) |

镜像检查器验证复位跳转、首卷边界、SPI PEIM、次卷结构与实际解压出的 DXE Core。历史单卷镜像、截断件、通用 virt 镜像、损坏的复位指令和损坏的压缩数据均被拒绝。

## 最终验证件

两套板级固件分别使用同一份 74 MiB 启动盘。RELEASE 登录后的命令输出摘录如下。最后一行是本轮 shell 根据分段输入生成的标记。

```text
Linux 6.12.62 loongarch64 GNU/Linux
Buildroot 2025.08.1
64
Loongson-2K1000LA Education Board

LS2K_74beb5e84adde3e4
```

| 文件 | SHA-256 |
|---|---|
| `UEFI.fd` | `2d81018b239818f4ed4a2bccf0d703f7b4722f24dc81c671ed4df28b3d8c1762` |
| `UEFI.DEBUG.fd` | `c9aa404f4036e880f75d1f5aaaa4972ba8c53013b2cd050f314ab864b9303009` |
| `ls2k-buildroot.img` | `a5fdb8c429134c169ba13222b6a6175573cd9235d0f5f4a42519f77f83216302` |

内核通过固件帧缓冲注册了 1024×768 的 efifb。驱动探测时还报告过时钟分频告警，未阻止本次串口登录。USB、显示和时钟外设的实物参数仍需分别采集。

## 原厂备份与实机边界

另一次复核找到了两份板型匹配的公开 PMON，并在组合模拟中启动了 Debian 和 Alpine 的原版发行介质。[版本、哈希与启动证据](DISTRO-BOOT.md)

板主确认原始 4 MiB 读件已删除。交接文档记载的 MD5 为 `d1d3da6bcea4067bb5b67f54e1f3415d`。仓库历史和检查的七个 Release 中未找到对应整片。公开的 `PAI_UDB_V1_5` PMON 文件有 1,044,980 字节，SHA-256 为 `90c03c380f446efc8967eeb28d2c4a6ff814874a7578eb003b7e16b56d6777f3`，补齐为 4 MiB 后 MD5 仍与记录不同。[公开参考件](https://github.com/loongson-community/pmon-ls2k1000la/blob/41760e8f600fd5cbdd3f34499b19c76e143e5380/zloader/gzrom-dtb.bin)

厂商模型和公开 PMON 都会输出 `Leveling failed!`。模拟器提供可工作的 RAM 和显示控制器，未仿真板上的 SII9022A HDMI 发射器。本次验证使用一个在线 CPU，第二核、真实 DDR 训练、物理 HDMI、NOR 掉电写入和实板冷启动仍待板上验证。[程序区和保留区布局](FLASHING.md)
