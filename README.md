# CH570Q_DAP

CH570Q（DFN-10，256 KB Flash / 12 KB RAM）单镜像无线 CMSIS-DAP 调试器。

## 角色（同一份固件/同一个 hex）

上电先打开 USB 探测 2 s（等待 PC 完成 reset/枚举）：

| 上电状态 | 角色 | 数据路径 |
|---|---|---|
| 检测到 USB 主机，且 2.5 s 内配对到无线 Target | **RF Host** | USB CMSIS-DAP (Bulk + HID) ↔ 2.4 GHz 无线 ↔ 对端 Target |
| 检测到 USB 主机，但 2.5 s 内无无线 Target | **Local（有线）** | USB CMSIS-DAP ↔ SWD（PA2/PA3）↔ 目标 MCU |
| 无 USB 主机活动（独立供电） | **RF Target** | 2.4 GHz 无线 ↔ SWD（PA2/PA3）↔ 目标 MCU |

两块板刷同一份 `obj/CH570Q_DAP.hex`：一块插电脑做 Host（无对端时自动回退为有线 DAP），一块独立供电接目标板做 Target。注意 Target 板不要同时插电脑 USB，否则会被识别为 USB 主机而进入 Host/Local。

单板插电脑使用时需等待约 2.5 s 完成探测/回退，之后才会出现可用的 CMSIS-DAP。

## 引脚

| 引脚 | 功能 |
|---|---|
| PA0 / PA1 | USB D− / D+ |
| PA2 | SWCLK（GPIO 推挽，GPIO_Shift 位引擎） |
| PA3 | SWDIO（双向，内部上拉） |
| PA7 | LED，高电平点亮 |

没有 UART、JTAG、nRESET、目标电源控制。SWD 只能用 GPIO 位模拟（最高约 10 MHz；CH570Q 的 SPI0 引脚无法映射到 PA2/PA3，故不支持 SPI-SWD）。

## 已去掉的内容

- 多 bank 角色切换（Local / Host / Target / FullRole / Dongle 多工程、启动桩、DFU Bootloader）
- DFU、USB CDC 串口、WebUSB、UART、JTAG、SPI-SWD（Local 模式保留为无线无对端时的运行时回退）
- 多份 `.bin/.hex/.dfu` 输出

编译源文件从 60+ 个降到约 28 个（`src/` 下按功能子目录组织：`bsp/`、`ch572/`、`dap/`、`rf/`、`usb/`）。

## 编译

MounRiver Studio 3 打开本目录（CH570Q、GCC12），直接 Build：

- 唯一烧录文件：`obj/CH570Q_DAP.hex`（仓库根目录同时附带一份预编译的 `CH570Q_DAP.hex`）
- 唯一的工程配置在 `.cproject` 中：头文件路径 `src`，链接脚本 `Ld/Link.ld`，无需改其他工程。

## 烧录

用 WCHISPTool / `wchisp` 通过 USB ISP（PA0/PA1）烧录 `CH570Q_DAP.hex` 到地址 `0x00000000`。没有 DFU，后续升级也只能走 ISP。

## 目录

```
src/main.c              USB 探测、Host/Target/Local 角色选择、协作主循环
src/app_config.h        单镜像统一配置（无 UART/JTAG/DFU/CDC/WebUSB）
src/bsp/                板级时钟、时基、LED、UID
src/ch572/              CH572/CH570 寄存器、启动、时钟、Flash UID 读取
src/dap/                CMSIS-DAP + SWD GPIO 后端（无 JTAG）
src/rf/                 2.4G 可靠流、DAP 消息、信道策略、Host/Target DAP 转发
src/rf/core/            WCH 2.4G PHY 基础驱动
src/usb/                USB FS：CMSIS-DAP v2 Bulk + v1 HID（无 CDC/DFU/WebUSB）
Startup/                启动汇编
Ld/Link.ld              单镜像链接脚本（Flash 0x0，RAM 0x20000000，栈 2048 B）
```

## 实测构建结果

GCC12（`-Os -Werror -Wall -Wextra`）编译链接通过：FLASH 29,680 B，RAM 12,160 B（其中 highcode 6568 B、data 20 B、bss 3524 B、栈 2048 B），RAM 链接断言全部通过。单文件预编译 `CH570Q_DAP.hex`：83,514 字节，SHA256 `8fb7174cf2e112129f73495903376982a874f3da7cdf73dead7339379bc15855`。

> 说明：启动汇编已取消旧多 bank 工程的 64 B 邮箱跳过区间（0x20000090–0x200000CF），highcode 全量拷贝，避免链接在 0x20000090 的 `RF_BasicProcess` 未被初始化而导致无线中断触发 HardFault/看门狗复位（表现为无线模式反复 USB 枚举）。

## 许可证与致谢

- 本工程以 **MIT License** 发布，见 [LICENSE](LICENSE)。
- 基于 AirDAP 精简重构；`src/dap/`（CMSIS-DAP 相关）与 `src/ch572/`（WCH 寄存器/启动定义）保留各自原始许可与版权声明，详见 [NOTICE](NOTICE) 及对应目录下的 `LICENSE` / `NOTICE`。
- 感谢 WCH（沁恒微电子）提供的 CH570/CH572 芯片文档、SDK 与工具链，以及 AirDAP 上游工程。
