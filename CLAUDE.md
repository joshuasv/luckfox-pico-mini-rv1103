# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Project Overview

This is the Luckfox Pico embedded Linux SDK — a Rockchip-based firmware build system for the Luckfox Pico family of SoCs (RV1103/RV1106). It produces bootable firmware images (U-Boot, Linux 5.10.160 kernel, root filesystem, media libraries, and applications) for 12+ hardware variants.

Target host: Ubuntu 22.04. Cross-compiler: `arm-rockchip830-linux-uclibcgnueabihf` (bundled in `tools/linux/toolchain/`).

## Build Commands

```bash
# Select board/storage/rootfs interactively (must run before first build)
./build.sh lunch

# Full build: uboot → kernel → rootfs → media → app
./build.sh

# Build individual components
./build.sh uboot
./build.sh kernel
./build.sh rootfs
./build.sh media
./build.sh app

# Package all images into firmware/
./build.sh firmware

# Interactive kernel/buildroot configuration
./build.sh kernelconfig
./build.sh buildrootconfig

# Clean
./build.sh clean

# Flash to device via USB (uses upgrade_tool)
./rkflash.sh
```

All build logic lives in `project/build.sh` (symlinked to `./build.sh`). Board selection writes a `project/cfg/BoardConfig.mk` symlink pointing to the chosen board config under `project/cfg/BoardConfig_IPC/`.

## Architecture

### Top-Level Components

| Directory | Role |
|-----------|------|
| `sysdrv/` | Kernel (5.10.160), U-Boot, Buildroot rootfs, MCU firmware |
| `media/` | Rockchip proprietary media stack (MPP, ISP, RGA, ROI, audio) |
| `project/app/` | Reference applications and shared components |
| `project/cfg/` | Per-board Makefile configs (19 variants) |
| `tools/linux/toolchain/` | Bundled ARM cross-compiler |

### Build Flow

1. `./build.sh lunch` sets `project/cfg/BoardConfig.mk` (board + storage + rootfs type)
2. Component builds are driven by Makefiles in `sysdrv/`, `media/`, and `project/app/`
3. `./build.sh firmware` packages outputs into flashable images using Rockchip pack tools
4. `./rkflash.sh` flashes via USB using `upgrade_tool`

### Board Configs (`project/cfg/BoardConfig_IPC/`)

Each `.mk` file controls: SoC variant, storage medium (SD/SPI_NAND/eMMC), rootfs type (Busybox/Buildroot), enabled features (WiFi, USB, ADB, SSH, Samba, Python3), camera/display settings, and overlay files. There are 19 configs covering RV1103 and RV1106 chip variants.

### Application Layer (`project/app/`)

- **rkipc/** — IP camera IPC application (C, Make-based)
- **ipcweb/** — Web management backend (C++, CMake ≥ 3.8)
- **wifi_app/** — WiFi stack (hostapd, wpa_supplicant)
- **uvc_app_tiny/** — USB Video Class reference app
- **rk_smart_door/** — Smart door reference app
- **component/rkadk/** — Rockchip Audio/Video Dev Kit (shared lib)
- **component/lvgl/** — LVGL graphics library for UI
- **component/third_libs/** — Third-party libraries

### Media Stack (`media/`)

Rockchip proprietary libraries built before applications:
- **mpp/** — Media Process Platform (H.264/H.265 encode/decode)
- **isp/** — Image Signal Processor library
- **rga/** — 2D graphics/scaling accelerator
- **rockit/** — Rockchip unified media framework
- **alsa-lib/** — Audio support

### Kernel & Drivers

Device trees are in `sysdrv/source/kernel/arch/arm/boot/dts/`. Out-of-tree kernel modules live in `sysdrv/drv_ko/`. MCU firmware (RT-Thread RTOS) is under `sysdrv/source/mcu/`.

## Key Configuration Files

- `project/cfg/BoardConfig.mk` — Active board config (symlink, set by `lunch`)
- `project/cfg-all-items-introduction.txt` — Documents every config variable
- `sysdrv/source/buildroot/` — Buildroot package configs
- Per-board `.mk` files use `RK_` prefixed variables throughout the build system

<!-- SPECKIT START -->
For additional context about technologies to be used, project structure,
shell commands, and other important information, read the current plan:
`specs/001-imx708-power-control/plan.md`
<!-- SPECKIT END -->
