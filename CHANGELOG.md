# Changelog

This file tracks local modifications to the Luckfox Pico SDK for the
`luckfox-pico-mini-rv1103` fork.

The upstream release notes live in `RK-RELEASE-NOTES-V1.4.1.txt`.

## [Unreleased]

> ⚠️ **IMX708 NOT YET TESTED ON HARDWARE.** The driver, device-tree
> node, Kconfig entry, and defconfig wiring compile and ship in this
> checkpoint, but the sensor has not been probed end-to-end. First
> boot of this image showed the expected `rkcif_update_sensor_info:
> stream[0] get remote terminal sensor failed!` messages because no
> camera was attached. Bring-up and validation are the next step.

### Added
- `drivers/media/i2c/imx708.c` — initial driver scaffolding for the Sony
  IMX708 sensor (Raspberry Pi Camera Module V3). Not yet verified on
  hardware.
- Kconfig entry `VIDEO_IMX708` (`drivers/media/i2c/Kconfig`) and matching
  `Makefile` rule.
- `CONFIG_VIDEO_IMX708=m` in `luckfox_rv1106_linux_defconfig`.
- Device-tree node `imx708@1a` in `rv1103-luckfox-pico-ipc.dtsi`, wired to
  a new `csi_dphy_input3` endpoint on the CSI DPHY. The node body carries
  the physical FPC pinout mapping (LuckFox ↔ RPi camera FPC) as a block
  comment for bring-up reference.
- `CLAUDE.md` — project guidance for Claude Code sessions.
- `.more-info/` — SoC/sensor/camera reference PDFs (RV1103 datasheet,
  IMX708/SC3336 datasheets, RPi Camera v3 schematic).
- `thirdparty/luckfox-pico-mini-b/` — registered as a git submodule
  (`github.com/themrleon/luckfox-pico-mini-b`) carrying Luckfox Pico
  Mini B reference materials (sample code, docs, tools). Pinned at the
  commit that includes the `blkenvflash.py` fix described below.
- `FLASHING.md` — SD-card flashing procedure for built images.

### Fixed
- `blkenvflash.py` (in the submodule): the partition parser silently
  skipped the rootfs partition because its regex only matched explicit
  sizes (e.g. `256M(userdata)`), not the U-Boot "rest of device" syntax
  `-(rootfs)`. Added a third regex branch for `-(name)`, set
  `size = None` in that case, and advanced `c_off` using the actual
  image size. Also guarded the debug `print` against `size=None`. Fix
  lives in the submodule commit `32b9b11`.

### Verified
- First successful SD boot of the Luckfox Pico Mini on `/dev/mmcblk1p6`
  ext4, rootfs auto-resized from 203049 to 30239968 blocks (~29 GiB) on
  first boot; userdata resized to 262144 blocks (256 MiB). Kernel
  5.10.160, Buildroot 2023.02.6. `usb0` RNDIS up, SSH functional.
