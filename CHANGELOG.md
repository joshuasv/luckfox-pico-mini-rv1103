# Changelog

This file tracks local modifications to the Luckfox Pico SDK for the
`luckfox-pico-mini-rv1103` fork.

The upstream release notes live in `RK-RELEASE-NOTES-V1.4.1.txt`.

## [Unreleased]

> ✅ **IMX708 END-TO-END BRING-UP COMPLETE.** A full 2304×1296 RAW10
> frame was captured from the Sony IMX708 (Raspberry Pi Camera Module V3)
> over MIPI CSI-2 to `/dev/video0`. See `docs/imx708-bringup/README.md`
> for the full debugging story; the captured image lives at
> `docs/imx708-bringup/images/04-final-color.jpg`. Residual CRC errors
> from the jumper-wire MIPI run at 900 Mbps/lane add speckle noise but
> the scene is clearly recognisable. ISP integration (rkipc / iqfiles)
> is a separate follow-up.

### Added
- `drivers/media/i2c/imx708.c` — initial driver scaffolding for the Sony
  IMX708 sensor (Raspberry Pi Camera Module V3), now verified
  end-to-end on hardware.
- `sysdrv/drv_ko/insmod_ko.sh` — `imx708.ko` is now loaded **before**
  `video_rkcif.ko`/`video_rkisp.ko` so the rkcif async notifier finds
  the sensor on its first scan, and `imx708` is added to the
  `__rmmod_camera_sensor` cleanup list.
- `docs/imx708-bringup/` — technical write-up of the bring-up with
  representative captured images and code excerpts.
- `.more-info/imx708_rpi.c` — pristine canonical Raspberry Pi IMX708
  driver kept as a reference for the sensor-tuning register tables.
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
- IMX708 probes at boot, binds to I2C 4-001a, registers `v4l-subdev2`,
  the rkcif async notifier links it into the media graph
  (`dphy0 matches imx708 4-001a:bus type 5`), `/dev/video0` opens, and
  a complete 2304×1296 RAW10-packed frame (3,981,312 bytes, BPL=3072)
  is delivered to user space and decodable to a recognisable image.
