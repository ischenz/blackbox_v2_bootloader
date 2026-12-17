# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## 项目概述

BlackBox V2 航模黑盒子的 Bootloader，目标芯片 STM32F411CEU6（512KB Flash / 128KB RAM，UFQFPN48）。固件通过 UART1（115200 baud）或 SD 卡升级：写入内部 Flash APP 区 → CRC32 校验 → 跳转 APP。基于 STM32CubeMX（HAL + LL）生成基础代码，工程文件为 `blackbox_v2_bootloader.ioc`。

代码注释、README 均为中文。上位机工具：https://github.com/LiHuashii/firmware_updater

## 构建与烧录

需要 `arm-none-eabi-` 工具链在 PATH 中（本机位于 `C:/tools/arm-gnu-toolchain-15.2.rel1-mingw-w64-i686-arm-none-eabi/bin/`），CMake 3.22+，MinGW Make。

```bash
cmake --preset Debug          # 配置；preset 可选 Debug/RelWithDebInfo/Release/MinSizeRel
cmake --build build/Debug     # 编译，输出 build/Debug/blackbox_v2_bootloader.elf 和 .bin
download.bat                  # Windows 批处理，OpenOCD + CMSIS-DAP 烧录（也可用 stm32f4x_daplink.cfg）
```

- 没有单元测试。
- 编译参数在 `cmake/gcc-arm-none-eabi.cmake`（`-mcpu=cortex-m4 -mfpu=fpv4-sp-d16 -mfloat-abi=hard`，Debug/Release 均为 `-Os`）。
- **链接脚本注意**：实际参与链接的是根目录 `stm32f411ceux_flash.ld`（在 toolchain 文件中指定），而不是 CubeMX 生成的 `STM32F411XX_FLASH.ld`。两个文件同时存在，改 Flash 布局请改前者。
- clangd 配置在 `.vscode/settings.json`，使用 `build/Debug/compile_commands.json`。

## Flash 布局（核心架构）

| 区域 | 地址 | 扇区 | 说明 |
|------|------|------|------|
| Bootloader | `0x08000000` | Sector 0~2 | 本程序，48KB |
| Info 信息区 | `0x0800C000` | Sector 3 | `fh_bl_info_t`：magic + boot/app 版本、升级标志等，带 CRC32 |
| APP 固件区 | `0x08010000` | Sector 4~7 | APP 程序，最大 448KB |

地址定义在 `fh_bootloader/fh_bootloader.h`。**任何修改都必须与 APP 工程的链接脚本保持一致**（APP 链接到 `0x08010000`）。

## 启动与升级流程

`main.c` 初始化（96MHz 时钟、GPIO、DMA、USART1、SDIO、FatFS、USB CDC）后调用 `fh_bl_boot()`（不返回）：

1. **读 Info 区**：CRC 或 magic 校验失败则视为无效，`upgrade_flag = 1` 强制升级。
2. **选择启动方式**（`fh_bl_update_check`，应用层注册的 `bb_bl_upgrade_check`，按键 PB12 按住开机才进入升级，否则正常跳转 APP）：
   - SD 卡根目录存在 `firmware.bin` → SD 升级
   - USB 枚举成功（等 `USBD_STATE_CONFIGURED`，3s 超时；VBUS 检测电路不可用，改用枚举状态判断主机连接）→ USB CDC 升级，超时回退 UART
   - 否则 → UART 升级
3. **升级路径**（三选一，通过 `fh_bl_register_upgrade(check_cb, exec_cb)` 注册）：
   - **UART**（`fh_bl_update_io()` + UART IO 回调）：擦除 APP 区 → 按包接收 → 逐包 ACK → 收到 CMD 帧后整体 CRC32 校验，失败则擦除重来 → 成功则写 Info 区、延时、跳转 APP。
   - **USB CDC**（`fh_bl_update_io()` + CDC IO 回调）：与 UART 完全相同的 fh_stream 协议与状态机，上位机把 CDC 当 COM 口用；升级前先等 USB 枚举完成（VBUS + `USBD_STATE_CONFIGURED`，3s 超时软重启）；CDC 接收中断把数据拷入 `Cdc_RingBuff`（1024B，ACK 逐包节流防溢出）。
   - **SD 卡**（`fh_bl_sd/`）：FatFs 读 `0:/firmware.bin`，复用同一套固件写入流水线（`fh_bl_firmware_write/finish`），成功后删除固件文件防止重复升级。
4. **跳转 APP**（`fh_bl_jmp_to_app`）：校验栈顶指针（0x20000000~0x20030000）和 Reset Handler 地址（0x08xxxxxx）→ 关中断、`HAL_DeInit`、清 SysTick/NVIC → `SCB->VTOR = app_addr` → 设置 MSP → 跳转。
5. 升级失败会 `NVIC_SystemReset()` 软重启。

关键细节：
- 升级成功后 **1 秒 `HAL_Delay(1000)` 才写 Info 区**（防止上电瞬间写入时断电损坏 Info 区，见 commit 661f9f4）。
- Flash 写入按字（4 字节）对齐：流水线内部 3072 字节起刷，末尾不足 4 字节补齐。

## fh_stream 协议

帧格式：`| 0x55 head | tag | length(1B) | value | crc32(小端) |`，CRC 覆盖 tag+length+value（不含 head），算法为标准 CRC32（IEEE 802.3，`fh_sw_crc`）。

| Tag | 方向 | 内容 | 说明 |
|-----|------|------|------|
| `0x00` DATA | 上位机→板 | `pack_id`(4B) + 固件数据 | 包 ID 从 0 严格递增，乱序丢弃 |
| `0x01` CMD | 上位机→板 | 固件整体 CRC32 | 传输结束，触发校验 |
| `0x02` ACK | 板→上位机 | `pack_id` / 结果(0 成功) | 每包应答 |

解析是逐字节喂入的状态机（`fh_stream_unpack`），RX 中断只负责把字节写入环形缓冲（UART `Uart1_RingBuff` / USB `Cdc_RingBuff`），主循环 `fh_bl_update_io` 通过 read/send 回调轮询读取（UART 与 USB CDC 复用同一状态机）。

## 模块结构

- `Core/` + `Drivers/` + `Middlewares/` + `FATFS/` + `USB_DEVICE/` — CubeMX 生成（HAL/LL、USART1 PB6/PB7、SDIO 4bit + DMA、FatFs on SD、USB CDC on PA11/PA12，PB10 原为 VBUS 检测但电路不可用，USB 连接改用枚举状态软件判断）。`usart.c` 内含 `printf` 重定向（阻塞 TX 到 UART1）。
- `fh_bootloader/`、`fh_bl_sd/`、`fh_stream/` — **git submodule**（github.com/ischenz/*）。修改子模块代码需在子模块内 commit 并在主仓库更新指针；首次 clone 需 `git submodule update --init`。
- `fh_ringbuff/`、`fh_sw_crc/` — 本仓库内普通目录。
- `fh_bootloader/fh_bootloader_app.c` — APP 侧使用的接口（设置升级标志），不参与本工程编译。

## 注意事项

- **CubeMX 重新生成**（.ioc，TargetToolchain=CMake）：会覆盖 `Core/`、`cmake/stm32cubemx/`、`Drivers/` 等，仅保留 USER CODE BEGIN/END 标记内的用户代码；自定义代码请放在标记内。新加的用户源码需手动加入根 `CMakeLists.txt` 的 `target_sources`（根 CMakeLists 只生成一次，不会被 CubeMX 覆盖）。
- **README 已过时**：`fh_bootloader/README.md` 描述的 UART2/STM32F407 与实际代码（UART1/STM32F411）不符，以 `fh_bootloader.h` 中的宏定义为准。
- USART1 RX 中断优先级 0（最高），115200 baud 逐字节中断接收。
- 外部晶振 HSE 8MHz（PH0/PH1），SYSCLK 96MHz（PLL M=7/N=336/P=4/Q=8，为 USB OTG FS 提供 48MHz 时钟）。
