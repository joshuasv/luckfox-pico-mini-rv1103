# Flashing the built firmware to an SD card

These instructions cover flashing the firmware produced by `./build.sh`
onto an SD card for the Luckfox Pico Mini (RV1103). They assume the
build already succeeded and `output/image/` contains the partition
images (`env.img`, `idblock.img`, `uboot.img`, `boot.img`,
`userdata.img`, `rootfs.img`, and `.env.txt`).

## Prerequisites

- An SD card (≥512 MiB; larger is fine — the rootfs auto-resizes to fill
  the device on first boot).
- The block device path for the card (e.g. `/dev/sda`, `/dev/mmcblk0`).
  **Double-check with `lsblk` before running the flash command — the
  wrong path will destroy unrelated data.**
- `sudo` access on the host.
- The patched `blkenvflash.py` from
  `thirdparty/luckfox-pico-mini-b/tools/` (see CHANGELOG — the upstream
  version silently skips the rootfs partition).

## Flash procedure

Replace `/dev/sdX` with the actual SD card device. Run from the
firmware output directory so that `blkenvflash.py` picks up `.env.txt`:

```bash
cd /home/rock/Projects/luckfox-pico-mini-rv1103/output/image
sudo python3 \
  /home/rock/Projects/luckfox-pico-mini-rv1103/thirdparty/luckfox-pico-mini-b/tools/blkenvflash.py \
  /dev/sdX
sync
```

Successful output looks like:

```
== blkenvflash.py 0.0.1 ==
writing to /dev/sdX
   mmcblk1: env.img size:32,768/32K (offset:0/0B) imgsize:32,768 (32K)
   mmcblk1: idblock.img size:524,288/512K (offset:32,768/32K) imgsize:188,416 (184K)
   mmcblk1: uboot.img size:262,144/256K (offset:0/0B) imgsize:262,144 (256K)
   mmcblk1: boot.img size:33,554,432/32M (offset:0/0B) imgsize:3,725,824 (3,725,824B)
   mmcblk1: userdata.img size:268,435,456/256M (offset:0/0B) imgsize:9,999,360 (9,765K)
   mmcblk1: rootfs.img size:rest (offset:0/0B) imgsize:207,922,176 (203,049K)
done.
```

If the `rootfs.img` line is missing, you are using the unpatched
upstream script — see the fix in the CHANGELOG.

## Partition layout

The Luckfox SDs are **not** MBR/GPT-partitioned. `blkenvflash.py` raw-
`dd`'s each image to a byte offset matching the `blkdevparts=` entry in
U-Boot env. The kernel rediscovers the partitions from its cmdline and
exposes them as `/dev/mmcblk1pN`. Consequence: `lsblk /dev/sdX` on the
host will show the card as a single 29 GiB disk with no partitions —
this is expected, not a failure.

| # | Name     | Size         | Offset (bytes) |
|---|----------|--------------|----------------|
| 1 | env      | 32 KiB       | 0              |
| 2 | idblock  | 512 KiB      | 32,768         |
| 3 | uboot    | 256 KiB      | 557,056        |
| 4 | boot     | 32 MiB       | 819,200        |
| 5 | userdata | 256 MiB      | 34,373,632     |
| 6 | rootfs   | rest of disk | 302,809,088    |

## Verifying a successful flash

Without a board, you can confirm the rootfs ext4 superblock landed
correctly by checking the magic bytes (`0xEF53`) at
`rootfs_offset + 1080`:

```bash
sudo dd if=/dev/sdX bs=1 skip=302810168 count=2 status=none | xxd
# expected: 00000000: 53ef
```

## First boot

Insert the card, connect the debug UART (TTL 1,500,000 baud on the
Luckfox header) and power the board. First boot performs an on-line
`resize2fs` of the rootfs to fill the card, then drops to a login
prompt. Expect boot to take a few extra seconds on first run.
