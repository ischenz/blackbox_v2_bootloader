# BlackBox V2 Bootloader

基于fh_stream传输协议的STM32 Bootloader项目。
BlackBox是一个航模黑盒子项目，为了使方便升级，便有了本项目。

## 项目描述

这是一个专为STM32F411CEUx微控制器设计的bootloader，支持通过串口进行固件更新。项目使用STM32CubeMX生成的基础代码，并集成了自定义的fh_stream传输协议、环形缓冲区和bootloader逻辑。

### 注意：
- 串口波特率使用115200以外的波特率可能乱码
- 按住按键开机可使用串口升级固件
- 将.bin固件放入FAT文件系统的TF卡中，命名为firmware.bin，插入TF卡开机即可完成升级，升级后自动删除bin文件，避免重复升级。

## 硬件规格

- **MCU**: STM32F411CEUx (Cortex-M4, 512K Flash, 128K RAM)
- **主频**: 100 MHz (HSE → PLL)
- **串口**: USART1 (PB6/TX, PB7/RX), 波特率 115200, 8N1
- **升级按键**: PB12（低电平触发升级模式）

## Flash 内存布局

| 区域 | 起始地址 | 扇区 | 用途 |
|------|----------|------|------|
| Bootloader | 0x08000000 | 0 ~ 2 | Bootloader 程序 |
| Info | 0x0800C000 | 3 | Bootloader 信息区（版本、升级标志、CRC等） |
| APP | 0x08010000 | 4 ~ 7 | 应用程序固件（4个扇区） |

## 软件要求

- GCC ARM None EABI 工具链 (`arm-none-eabi-gcc`)
- CMake 3.22+
- MinGW Make（Windows）或 Make（Linux/Mac）
- OpenOCD（用于下载和调试）
- STM32CubeMX（用于配置修改）

## 使用方法

### 克隆项目

```bash
git clone --recurse-submodules git@github.com:ischenz/blackbox_v2_bootloader.git
```

如果已克隆但未获取子模块：

```bash
git submodule update --init
```

### 构建

```bash
# 配置（Debug 模式）
cmake --preset Debug

# 编译
cmake --build build/Debug
```

其他预设：`Release`、`RelWithDebInfo`、`MinSizeRel`。

构建产物：
- `build/Debug/blackbox_v2_bootloader.elf`
- `build/Debug/blackbox_v2_bootloader.bin`

### 烧录

使用 OpenOCD 或 STM32CubeProgrammer 烧录 `.elf` 或 `.bin` 文件到 0x08000000。

## 升级触发方式

| 方式 | 说明 |
|------|------|
| 按键触发 | 上电时按住 PB12，进入升级模式 |
| 标志触发 | Info 区 upgrade_flag 为 1 时，自动进入升级模式（如上次升级失败） |

启动流程：
1. 读取 Info 区并校验 CRC
2. 打印系统信息
3. 检查升级触发条件 → 进入升级模式 或 跳转 APP
4. 跳转 APP 前校验栈顶指针和 Reset Handler 地址合法性

## fh_stream 传输协议

协议格式：

| head | tag | length | value | crc |
|------|-----|--------|-------|-----|
| 0x55 | 命令标识 | 数据长度 | 数据内容 | CRC32 校验 |

### TAG 定义

| TAG | 值 | 方向 | 说明 |
|-----|-----|------|------|
| DATA | 0x00 | PC → MCU | 固件数据包，value 前4字节为包ID（递增），后续为固件数据 |
| CMD | 0x01 | PC → MCU | 传输完成命令，value 为4字节 APP 固件 CRC32 |
| ACK | 0x02 | MCU → PC | 应答，value 为4字节包ID 或 状态码（0=成功, 1=失败） |

### 示例

| head | tag | length | value | crc |
|------|-----|--------|-------|-----|
| 0x55 | 0x00 | 0x01   | 0x12  | 0xXX |

### 固件传输流程

1. **数据包传输**：
   - 上位机分批发送数据包，前4字节为包ID（从0递增）
   - Bootloader 接收数据包，校验包ID是否连续递增
   - Bootloader 校验数据包 CRC，若成功则返回 ACK 响应
   - 数据缓冲至 3072 字节后批量写入 Flash（4字节对齐）

2. **ACK 响应**：
   - TAG: 0x02 (ACK)
   - Value: 4字节包ID
   - 上位机收到 ACK 后发送下一帧数据包，包ID加一

3. **传输完成**：
   - 上位机发送全部数据包后，发送完成命令
   - TAG: 0x01 (CMD)
   - Value: 4字节 APP 固件 CRC32 校验值

4. **CRC 校验结果**：
   - TAG: 0x02 (ACK)
   - Value: 4字节 uint32_t（0=成功, 1=失败）

5. **校验与跳转**：
   - Bootloader 接收完成命令，写入剩余缓冲数据
   - 校验 APP 固件的 CRC32
   - 校验成功则写入 Info 区并跳转到 APP 执行

## 项目结构

```
├── Core/                  # STM32 HAL/LL 用户代码
│   ├── Inc/               # 头文件（main, gpio, usart 等）
│   └── Src/               # 源文件（main, gpio, usart, 中断服务等）
├── Drivers/               # CMSIS 和 STM32F4xx HAL 驱动
├── fh_bootloader/         # Bootloader 核心逻辑（启动、Flash操作、升级流程、APP跳转）
├── fh_ringbuff/           # 环形缓冲区（UART 接收解耦）
├── fh_stream/             # 流传输协议（git submodule，帧打包/解包）
├── fh_sw_crc/             # 软件 CRC32 实现
├── cmake/                 # CMake 工具链配置和 STM32CubeMX 子配置
├── startup_stm32f411xe.s  # 启动汇编和中断向量表
├── stm32f411ceux_flash.ld # 链接脚本
└── build/                 # 构建输出目录（gitignore）
```

## 许可证

本项目采用 MIT 许可证。详见 LICENSE 文件。

## 贡献

欢迎提交 Issue 和 Pull Request 来改进项目。

上位机链接：https://github.com/LiHuashii/firmware_updater
