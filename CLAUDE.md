# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Build System

- **Toolchain**: ARM GCC (`arm-none-eabi-`), CMake 3.22+, MinGW Makefiles on Windows
- **Configure**: `cmake --preset Debug` (or `Release`, `RelWithDebInfo`, `MinSizeRel`)
- **Build**: `cmake --build build/Debug` (or other preset)
- **Flash/Debug**: OpenOCD (configured in `.vscode/launch.json`)
- **Output**: Produces both `.elf` and `.bin` (via `arm-none-eabi-objcopy` post-build step)

## Target Hardware

STM32F411CEUx (Cortex-M4, FPU, 512K Flash @ 0x08000000, 128K RAM @ 0x20000000).
Core clock: 96 MHz (HSE → PLL: /7 × 336 / 4).

## Flash Memory Layout

| Region | Start | Sector | Purpose |
|--------|-------|--------|---------|
| Bootloader | 0x08000000 | 0–2 | Bootloader code |
| Info | 0x0800C000 | 3 | `fh_bl_info_t` struct (boot state, upgrade flags, version, CRC) |
| APP | 0x08010000 | 4–7 | Application firmware (4 sectors) |

## Architecture

### Boot Sequence (`main.c` → `fh_bl_boot()`)
1. Init HAL, clock, GPIO, UART1 (921600 baud, interrupt-driven RX)
2. Set CRC function (`fh_sw_crc32`) for stream protocol
3. Init ring buffer, start UART RX DMA, call `fh_bl_boot()`
4. After boot: infinite loop (does nothing — bootloader either jumps to app or resets)

### `fh_bootloader/fh_bootloader.c` — Core Logic
- **`fh_bl_boot()`**: Reads info struct from flash → CRC-validates it → prints hello → checks upgrade trigger (key press on PB12 or `upgrade_flag`) → either enters upgrade mode or jumps to APP.
- **`fh_bl_update()`**: Loops reading UART bytes via ring buffer, feeding them to `fh_stream_unpack()`. Handles two tag types:
  - `FH_STREAM_TAG_DATA`: Firmware data packets (4-byte pack_id + data), writes to flash in 3072-byte chunks via a 4096-byte buffer.
  - `FH_STREAM_TAG_CMD`: End-of-transmission with expected CRC32 of the full APP image. Validates CRC and ACKs success (0) or failure (1).
- **`fh_bl_jmp_to_app()`**: Validates APP's stack pointer (must be in 0x20000000–0x20030000) and reset handler (must be in 0x08000000–0x08100000), then disables interrupts, clears NVIC, sets VTOR, sets MSP, and jumps.
- **Flash helpers**: `fh_bl_info_write()`, `fh_bl_info_read()`, `fh_bl_clear_app()`, `stm32_flash_write()` — all use HAL_FLASH APIs with proper unlock/lock.

### `fh_ringbuff/ringbuff.c` — Ring Buffer
Simple 256-byte FIFO (`RingBuff_t`). Used to decouple UART RX ISR from main loop processing. `Write_RingBuff()` called from ISR, `Read_RingBuff()` called from bootloader update loop.

### `fh_sw_crc/fh_sw_crc.c` — Software CRC32
Standard table-driven CRC32 (same as zlib/ethernet CRC32). Initial value 0xFFFFFFFF, final XOR 0xFFFFFFFF.

### `fh_stream/` — Stream Protocol (git submodule)
Protocol framing layer, added as a git submodule (`git@github.com:ischenz/fh_stream.git`). Frame format:
```
| head (0x55) | tag | length | value | crc |
```
Key API:
- `fh_stream_set_crc_func()` — register external CRC function
- `fh_stream_unpack()` — feed bytes, returns `FH_STREAM_EVENT_FRAME_RECEIVED` when a complete frame is assembled
- `fh_stream_pack()` — build a frame into buffer, returns total frame length
- Types: `fh_stream_frame_t`, `value_type`, `length_type`, `crc_type`
- Tags: `FH_STREAM_TAG_ACK` (0x02), `FH_STREAM_TAG_DATA`, `FH_STREAM_TAG_CMD` (0x01)
- When cloning this repo, run `git submodule update --init` to fetch fh_stream.

### GPIO / Key Detection
PB12 is the boot key. Pulled low (`FH_BL_KEY_PRESSED == 0`) enters upgrade mode. Defined in `main.h`.

### `fh_bl_info_t` (Info Struct)
Persistent struct stored at 0x0800C000 (Sector 3). Contains: magic (0x5A5A5A5A), boot/app versions, app size/address, upgrade flag/type, boot count, CRC32 of app, CRC32 of the struct itself. When info CRC is invalid, the struct is zeroed and `upgrade_flag` is set, forcing an upgrade on next boot.

## Key Design Decisions

- **Delayed flash write**: Data is buffered until ≥3072 bytes before writing to flash to reduce erase/write cycles.
- **4-byte aligned flash write**: STM32F4 flash must be written as words. The final flush pads to 4 bytes.
- **Write buffer is static**: A 4096-byte static buffer in `fh_bootloader.c` avoids heap usage.
- **1-second delay before app jump**: `HAL_Delay(1000)` before writing info and jumping to app (commit `661f9f4` — prevents power-loss corruption during write).
- **Dual upgrade triggers**: Physical button (PB12) or software flag in info struct.

## Source Organization

```
Core/               STM32CubeMX-generated HAL code (user code in USER CODE blocks)
fh_bootloader/      Bootloader core (boot sequence, flash ops, update loop, app jump)
fh_ringbuff/        Ring buffer (UART RX decoupling)
fh_sw_crc/          CRC32 implementation
fh_stream/          Stream protocol framing (git submodule — run `git submodule update --init`)
cmake/              Toolchain files (gcc-arm-none-eabi.cmake) + STM32CubeMX sub-config
startup_stm32f411xe.s   Assembly startup + vector table
stm32f411ceux_flash.ld  Linker script (active)
STM32F411XX_FLASH.ld    Alternate linker script (newer, with TLS support)
```

## Upstream Companion

The PC-side firmware uploader tool is at: https://github.com/LiHuashii/firmware_updater
