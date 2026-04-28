# Bringing up the Raspberry Pi Camera Module V3 (IMX708) on a Luckfox Pico Mini B (RV1103)

> Status: **end-to-end capture working.** A full 2304×1296 RAW10 frame
> reaches user space; the scene is clearly recognisable. CRC noise from
> the jumper-wire MIPI run is the remaining quality limit.

This document walks through the bring-up, fix by fix, in the order I hit
each blocker. It's written so a reader who has never touched a Rockchip
BSP can follow along, and so I (or future-me) can re-do it without
re-deriving every dead end.

The host SoC is a Rockchip **RV1103** running the vendor's 5.10.160
kernel + Buildroot 2023.02.6 image, on the LuckFox Pico Mini B board.
The sensor is the **Sony IMX708** that ships on the Raspberry Pi
Camera Module V3.

The full driver lives at
[`sysdrv/source/kernel/drivers/media/i2c/imx708.c`](../../sysdrv/source/kernel/drivers/media/i2c/imx708.c)
and the canonical Raspberry Pi reference is at
[`.more-info/imx708_rpi.c`](../../.more-info/imx708_rpi.c).

---

## TL;DR — six things had to be fixed before a frame came out

| # | Layer | Symptom | Root cause |
|---|---|---|---|
| 1 | I²C / driver | `imx708 4-001a: control init failed: -22` | `V4L2_CID_TEST_PATTERN` is a MENU type but I created it with `v4l2_ctrl_new_std` (which rejects MENUs with `-EINVAL`). |
| 2 | rkcif notifier | `imx708` driver bound, but no `v4l-subdev*` for it; no `/dev/video*` could be opened | `imx708.ko` loaded *after* `video_rkcif.ko`, so rkcif's async sensor notifier had already given up. |
| 3 | rkcif glue | `update sensor info failed -515` on every `open(/dev/video0)` | Driver missing `.g_frame_interval` op; rkcif treats `-ENOIOCTLCMD` (=515) as fatal. |
| 4 | rkcif streamon | `crop size is bigger than input` → `VIDIOC_STREAMON returned -EINVAL` | Driver reported `V4L2_SEL_TGT_CROP_BOUNDS` in **sensor pixel-array** coords (4608×2592); rkcif compares those bounds directly against the post-binning output (2304×1296). |
| 5 | sensor not streaming | rkcif/CSI2/DPHY all ON, dphy at 900 Mbps, but **no MIPI data**, 43-second wait | Register table was the bare PLL/lane setup. Missing the undocumented analog-bias / ADC / PLL-trim registers from the canonical RPi driver. |
| 6 | data interpretation | Captured 3.98 MB, but my decoder showed three repeating vertical bands | Format on `/dev/video0` is **MIPI RAW10 packed** (4 pixels in 5 bytes, padded to 3072 BPL), not 16-bit unpacked. |

After all six are addressed, `v4l2-ctl --stream-mmap=1 --stream-count=1`
returns in 1 second with a complete frame, and a packed-RAW10 decoder
produces this:

![The first end-to-end frame from the IMX708](images/04-final-color.jpg)
*Center: lens looking at a circular ceiling fixture. Speckle is from
CRC bit-flips on the jumper wires. Heavy color fringing because we
have no white-balance / color-correction matrix — that's an ISP-layer
problem, not a sensor-layer problem.*

A grayscale view (no demosaic) shows the scene more cleanly:

![Grayscale view of the same frame](images/05-final-gray.png)

---

## Hardware setup

![The bring-up rig](images/setup.jpeg)
*LuckFox Pico Mini B (top right, USB-C powered) → 20-pin FPC breakout
(top, FPC-20P 1.0 mm) → ~25 cm of color-coded jumper wires →
22-pin FPC breakout (middle right, FPC-22P 0.5 mm) → standard
"Raspberry-15oFPC" orange flex → Raspberry Pi Camera Module V3 in its
acrylic case (bottom left). The host laptop sits to the right with USB
serial + USB-RNDIS to the board.*

The two adapter boards are necessary because the LuckFox Pico Mini B
exposes its CSI on a 20-pin 1.0 mm FPC connector while the RPi Camera
V3 uses a 22-pin 0.5 mm flex — there's no direct cable between them.
The downside is what you see in the photo: about 25 cm of un-shielded
single-ended jumper wires carrying differential MIPI D-PHY pairs that
were spec'd for ~10 cm of controlled-impedance flex. At 900 Mbps/lane
this is well outside the eye-diagram budget. The driver reaches "frame
in user space" anyway because MIPI's CRC failure mode is graceful (the
receiver hands the data to DMA regardless), so we get a recognisable
image with bit-flip speckle on top. A real shielded FPC adapter would
turn the speckle into clean pixels.

---

## How I worked

I had direct serial access to the board (`/dev/ttyUSB1` @ 115200) and
later usb0 RNDIS for SSH. Almost every diagnostic in this doc is a
small `pyserial` script run from the host that:

1. logs in if it sees `luckfox login:`,
2. sends a few commands,
3. drains the serial buffer between each command,
4. captures `dmesg` after each step.

That gave me a fast inner loop: edit driver source on host → rebuild →
reflash → boot → run a one-shot diagnostic → look at dmesg + sysfs +
v4l2-ctl. No need to babysit minicom by hand.

---

## Layer 1 — driver loads, but probe fails

I'd already built a minimal driver (chip-ID read, format/crop ops, a
small register table) and a DT node. The boot log was clean except
for this:

```
imx708 4-001a: IMX708 detected (chip ID 0x0708)
imx708 4-001a: control init failed: -22
imx708: probe of 4-001a failed with error -22
```

Chip-ID readback works — the I²C wiring is right and the driver is
talking to the sensor. `-22` is `-EINVAL`. The error string points at
`v4l2_ctrl_handler_init` failing.

Counting the controls I added (`PIXEL_RATE`, `LINK_FREQ`, `VBLANK`,
`HBLANK`, `EXPOSURE`, `ANALOGUE_GAIN`, `DIGITAL_GAIN`, `HFLIP`,
`VFLIP`, `TEST_PATTERN`) gives ten — matches the size hint passed to
`v4l2_ctrl_handler_init(hdlr, 10)`. So that's not it.

Looking at where v4l2-core sets `-EINVAL` (vs the more common
`-ERANGE` for bad min/max), the only path that fits is in
`v4l2_ctrl_new_std()`:

```c
/* drivers/media/v4l2-core/v4l2-ctrls.c */
if (type == V4L2_CTRL_TYPE_MENU ||
    type == V4L2_CTRL_TYPE_INTEGER_MENU ||
    type >= V4L2_CTRL_COMPOUND_TYPES) {
    handler_set_err(hdl, -EINVAL);
    return NULL;
}
```

`v4l2_ctrl_fill()` resolves `V4L2_CID_TEST_PATTERN` to type
`V4L2_CTRL_TYPE_MENU`, and `v4l2_ctrl_new_std()` refuses to create
menu-typed controls. The companion API is `v4l2_ctrl_new_std_menu_items()`
(used by the canonical `imx219.c`).

### Fix

```c
static const char * const imx708_test_pattern_menu[] = {
    "Disabled",
    "Solid Color",
    "Eight Vertical Colour Bars",
    "Colour Bars With Fade to Grey",
    "PN9",
};

/* in imx708_init_controls(): */
v4l2_ctrl_new_std_menu_items(hdlr, &imx708_ctrl_ops,
                             V4L2_CID_TEST_PATTERN,
                             ARRAY_SIZE(imx708_test_pattern_menu) - 1,
                             0, 0, imx708_test_pattern_menu);
```

After the fix `imx708 4-001a: IMX708 detected (chip ID 0x0708)` is the
last imx708 line in dmesg — no more "control init failed".

---

## Layer 2 — driver bound, but not in the media graph

`/sys/bus/i2c/devices/4-001a/driver` linked to `imx708`. `lsmod`
showed `imx708` loaded. Yet:

```
$ ls /sys/class/video4linux/v4l-subdev*/name | xargs -I{} cat {}
rockchip-mipi-csi2
rockchip-csi2-dphy0
rkisp-isp-subdev
```

No `imx708 4-001a` subdev. And `/sys/bus/i2c/devices/4-001a/video4linux/`
didn't exist. The driver bound, but nothing pulled the v4l2 subdev
into the media topology, so no `/dev/video*` was usable.

The `dmesg` smoking gun was the timing:

```
[ 6.084146] rkcif-mipi-lvds: Async subdev notifier completed
[67.075250] imx708 4-001a: IMX708 detected (chip ID 0x0708)
```

`video_rkcif.ko` registers an async notifier at probe (~T+6 s). It
waits for the configured sensor subdev to register itself, and then
times out. We loaded `imx708.ko` 60 seconds later — too late, the
notifier had already given up, and the topology is sealed at that
point.

The vendor's `insmod_ko.sh` controls module load order. Sensor
modules go in **before** rkcif/rkisp:

```bash
# sysdrv/drv_ko/insmod_ko.sh
__insmod imx415.ko
__insmod imx708.ko        # ← added
__insmod os04a10.ko
…
__insmod video_rkcif.ko
__insmod video_rkisp.ko
```

I also added `imx708` to the `__rmmod_camera_sensor` cleanup list so
unused sensors get garbage-collected like their siblings.

### Verified after reflash

```
v4l-subdev0: rockchip-mipi-csi2
v4l-subdev1: rockchip-csi2-dphy0
v4l-subdev2: imx708 4-001a    ← now registered
v4l-subdev3: rkisp-isp-subdev
v4l-subdev4: rkcif-mipi-lvds

[5.851783] rockchip-csi2-dphy csi2-dphy0: dphy0 matches imx708 4-001a:bus type 5
```

The DPHY now matches our subdev — the receiver knows about the sensor.

---

## Layer 3 — `open(/dev/video0)` returns -EPROBE_DEFER (-515)

```
v4l2-ctl --info → ok
v4l2-ctl --list-formats → ok (RG10/BA10/GB10/BG10/Y10)
v4l2-ctl --stream-mmap=1 --stream-count=1 …
   → VIDIOC_STREAMON returned -1 (Invalid argument)
   → kernel: rkcif_update_sensor_info: get terminal imx708 4-001a g_frame_interval failed!
   → kernel: stream_cif_mipi_id0: update sensor info failed -515
```

`-515` looks like `-EPROBE_DEFER`, but in this context it's
`-ENOIOCTLCMD` — that's literally what `v4l2_subdev_call` returns when
an op is missing. From rkcif's view, the missing op aborts every
streamon attempt:

```c
/* drivers/media/platform/rockchip/cif/capture.c — rkcif_update_sensor_info() */
ret = v4l2_subdev_call(terminal_sensor->sd, video,
                       g_frame_interval, &terminal_sensor->fi);
if (ret) {                         /* note: any non-zero, even ENOIOCTLCMD */
    v4l2_err(&stream->cifdev->v4l2_dev,
        "%s: get terminal %s g_frame_interval failed!\n",
        __func__, terminal_sensor->sd->name);
    return ret;
}
```

(`get_mbus_config` two lines up tolerates `-ENOIOCTLCMD`. `g_frame_interval`
doesn't.)

### Fix

```c
static int imx708_g_frame_interval(struct v4l2_subdev *sd,
                                   struct v4l2_subdev_frame_interval *fi)
{
    fi->interval.numerator   = 1;
    fi->interval.denominator = 30;
    return 0;
}

static const struct v4l2_subdev_video_ops imx708_video_ops = {
    .s_stream         = imx708_set_stream,
    .g_frame_interval = imx708_g_frame_interval,
};
```

After this, `v4l2-ctl --info` returns Driver Info instead of error,
and `--list-formats` works.

---

## Layer 4 — STREAMON: "crop size is bigger than input"

Pipeline opens, but:

```
rkcif-mipi-lvds: stream[0] start streaming
rkcif-mipi-lvds: crop size is bigger than input
VIDIOC_STREAMON returned -1 (Invalid argument)
```

Tracing this string in rkcif:

```c
/* capture.c — rkcif_sanity_check_fmt() */
if (crop->width  + crop->left > input.width ||
    crop->height + crop->top > input.height) {
    v4l2_err(v4l2_dev, "crop size is bigger than input\n");
    return -EINVAL;
}
```

`input` is the sensor's reported format size — 2304×1296 (the binned
output). `crop` is filled from the sensor's `get_selection` for
`V4L2_SEL_TGT_CROP_BOUNDS`:

```c
/* capture.c — rkcif_sync_crop_info() */
input_sel.target = V4L2_SEL_TGT_CROP_BOUNDS;
ret = v4l2_subdev_call(dev->terminal_sensor.sd,
                       pad, get_selection, NULL, &input_sel);
if (!ret) {
    stream->crop[CROP_SRC_SENSOR] = input_sel.r;   /* 4608×2592! */
    stream->crop_mask |= CROP_SRC_SENSOR_MASK;
}
```

V4L2 says CROP_BOUNDS is in **sensor pixel-array** coordinates. The
IMX708 array is 4608×2592 (active region after the 8/16-pixel optical
black border). Our binned output is 2304×1296. rkcif compares them
directly: 4608 > 2304 → fail.

Two valid responses: report bounds matching the format (incorrect per
V4L2 but rkcif-friendly) or stop reporting CROP_BOUNDS at all and let
rkcif fall back to format size — which is exactly what `sc3336.c` (the
working sibling) does: it doesn't implement `get_selection`.

I went with "drop the CROP_BOUNDS case". Smaller delta, and it lets
rkcif's else-branch run:

```c
} else {
    stream->crop_mask &= ~CROP_SRC_SENSOR_MASK;
    dev->terminal_sensor.selection.r = dev->terminal_sensor.raw_rect;
}
```

`raw_rect` was already populated from `rkcif_get_input_fmt()` =
`{0, 0, 2304, 1296}`, so the check `2304 + 0 > 2304` is false and
streamon continues.

### Fix

```c
static int imx708_get_selection(...)
{
    switch (sel->target) {
    case V4L2_SEL_TGT_CROP: { … return 0; }
    case V4L2_SEL_TGT_NATIVE_SIZE:
        sel->r.top = 0; sel->r.left = 0;
        sel->r.width = IMX708_NATIVE_WIDTH;
        sel->r.height = IMX708_NATIVE_HEIGHT;
        return 0;
    }
    /* CROP_BOUNDS intentionally not implemented — see comment. */
    return -EINVAL;
}
```

After this, dmesg shows:

```
rkcif-mipi-lvds: stream[0] start streaming
rockchip-mipi-csi2 mipi0-csi2: stream ON
rockchip-csi2-dphy0: dphy0, data_rate_mbps 900
csi2_dphy_s_stream stream on:1, dphy0, ret 0
```

So far so good — except `v4l2-ctl` then hangs for 43 seconds and
returns 0 bytes. The kernel logs nothing more. The pipeline is
**ready to receive**, but the sensor isn't actually emitting.

---

## Layer 5 — register table was a stub

I had a "minimal" register table I'd hand-crafted to set the PLL,
the MIPI lane count, and the timing. ~17 entries:

```c
static const struct imx708_reg imx708_common_regs[] = {
    {0x0114, 0x01},  /* 2 lanes */
    {0x0128, 0x00},
    /* 24 MHz EXCK */
    {0x012A, 0x18}, {0x012B, 0x00},
    /* PLL config */
    {0x0301, 0x01}, …
    /* RAW10 output */
    {0x0112, 0x0A}, {0x0113, 0x0A},
};
```

Sensors are not soft-reset-and-PLL-only. They have **dozens of
undocumented analog-bias / ADC / per-lane PLL trim registers** in the
`0x33xx` / `0xF0xx` / `0xB0xx` ranges that the manufacturer ships in
the reference driver as opaque magic. Without them, the chip-ID is
readable, the PLL spins, but the MIPI tx never produces a valid frame.

The canonical Raspberry Pi `imx708.c`
([`.more-info/imx708_rpi.c`](../../.more-info/imx708_rpi.c)) ships
**~50 entries in `mode_common_regs[]`** and **~92 in
`mode_2x2binned_regs[]`**:

```c
/* Sourced verbatim from raspberrypi/linux mode_common_regs */
static const struct imx708_reg imx708_common_regs[] = {
    {0x0100, 0x00},
    {0x0136, 0x18},  {0x0137, 0x00},
    {0x33F0, 0x02},  {0x33F1, 0x05},
    {0x3062, 0x00},  {0x3063, 0x12},
    {0x3068, 0x00},  {0x3069, 0x12},
    {0x306A, 0x00},  {0x306B, 0x30},
    /* … 47 more entries, almost all undocumented … */
    {0xB0B6, 0x01},
    {0xE829, 0x00},
    {0xF001, 0x08},  {0xF003, 0x08},
    {0xF00D, 0x10},  {0xF00F, 0x10},
    {0x0112, 0x0A},  {0x0113, 0x0A},  /* RAW10 */
    {0x0114, 0x01},                    /* 2 lanes */
    /* … */
};
```

I replaced both tables verbatim from the canonical driver, plus the
2-entry `link_450Mhz_regs` for the 450 MHz link-frequency trim
(`0x030E=0x01, 0x030F=0x2C`) appended to the binned mode block.

I also corrected `IMX708_PIXEL_RATE` (180 → 590 MHz, the value the
canonical driver uses for V4L2_CID_PIXEL_RATE) and the binned mode's
HMAX/VMAX (`4000/1500` → the actual `7824/1336` programmed by
register `0x0342`/`0x0343` and `0x0340`/`0x0341` in the new table) so
the V4L2 vblank/exposure clamps reflect the real timing.

After reflash the difference was unmistakable:

```
[304.989078] rockchip-mipi-csi2 mipi0-csi2: stream on, src_sd: 4bec8dcf
[304.989192] rockchip-csi2-dphy0: dphy0, data_rate_mbps 900
[305.035673] mipi-csi2-hw ERR1:0x1000000 (crc,vc: 0)   ← MIPI traffic!
[305.035780] mipi-csi2-hw ERR1:0x1000000 (crc,vc: 0)
[305.035832] mipi-csi2-hw ERR1:0x1000000 (crc,vc: 0)
…
** 15606 console messages dropped **
```

CRC errors, but **15,000+ MIPI packets in a fraction of a second**
where there had been silence before. The sensor was finally streaming.
v4l2-ctl returned in 1 second with `/tmp/frame.raw` = 3,981,312 bytes.

---

## Layer 6 — the data was real, but I was decoding it wrong

`hexdump -C /tmp/frame.raw | head` showed *patterned* data, not noise:

```
00000000  42 0c 20 84 00 41 04 21  80 10 41 08 10 84 00 01  |B. ..A.!..A.....|
00000010  08 11 80 10 41 0c 30 84  00 41 08 21 c0 10 43 08  |....A.0..A.!..C.|
…
```

Histogram across 64-buckets of 10-bit values: bimodal, full 0–1023
range, mean ~264. Real image content.

I assumed RG10 = "16-bit unpacked SRGGB10", reshape 4608 BPL × 1296,
and got this:

![Wrong-stride render at 5888 BPL](images/03-wrong-stride-5888.jpg)
*Heavy vertical green stripes — the Bayer alignment is off because
the reshape stride is wrong.*

Autocorrelation said horizontal periodicity at lag 5/10/20 — too
regular for a real scene, classic "mis-strided rendering" signature.

I queried v4l2 for the **actual** layout it was using:

```
$ v4l2-ctl -d /dev/video0 --get-fmt-video
Format Video Capture Multiplanar:
    Width/Height      : 2304/1296
    Pixel Format      : 'RG10'
    Plane 0           :
       Bytes per Line : 3072        ← not 4608, not 5888
       Size Image     : 3981312     ← exactly the file size
```

3072 BPL × 1296 H = 3,981,312 — a complete frame. And 3072 = 2880
(packed RAW10 payload for 2304 px = 2304 × 10/8) padded to a 256-byte
boundary. So `RG10` on this rkcif path is delivered as **MIPI RAW10
packed** (4 pixels per 5 bytes), not as 16-bit unpacked words.

### The decoder that finally worked

```python
W, H, BPL = 2304, 1296, 3072
PACKED_PER_ROW = W * 5 // 4   # 2880

pixels = np.empty((H, W), dtype=np.uint16)
for r in range(H):
    row = data[r*BPL : r*BPL + PACKED_PER_ROW]
    g = row.reshape(-1, 5)                      # (576, 5)
    high = g[:, :4].astype(np.uint16) << 2      # MSBs of 4 pixels
    lsb  = g[:, 4].astype(np.uint16)            # 4× 2-bit LSBs in byte 4
    low = np.stack([(lsb >> i) & 0x3 for i in (0, 2, 4, 6)], axis=1)
    pixels[r] = (high | low).reshape(-1)
```

Demosaic SRGGB → per-channel percentile stretch → JPEG, and out comes
the picture at the top of this document.

---

## Where the residual noise comes from

All the speckle and rainbow color fringing in the final image is
straightforward to attribute:

- **CRC bit-flips** at MIPI 900 Mbps/lane. `dmesg` was full of
  `mipi-csi2-hw ERR1:0x1000000 (crc, vc: 0)` (= `CSIHOST_ERR1_ERR_CRC`,
  bit 24). MIPI-CSI2 is meant to run on a controlled-impedance flex
  cable. Mine is a hand-soldered jumper-wire harness. At 900 Mbps the
  eye closes very quickly under those conditions; the receiver locks
  bit clock but loses data integrity on the long-packet payloads.
  Nothing about the sensor or driver fixes that — only better wiring,
  or a lower link frequency mode, will.
- **No white balance, no color matrix, no gamma**. We're staring at
  the raw sensor counts. Greens look much brighter than red/blue
  because the Bayer matrix has 2× the green sites, and the
  per-channel histogram stretch I used in the demosaic step amplifies
  whichever channel was brightest. A real ISP (or a software demosaic
  with sensor-specific calibration) handles this. Rockchip's `rkipc`
  + `iqfiles` is the on-device path; libraries like `rawpy` do it on
  the host.

Both of these are out of scope for "is the sensor producing usable
frames?" The answer there is yes.

---

## What's still loose

- **rkipc / rkmedia integration.** The Luckfox wiki says rkipc
  generates `/etc/rkipc.ini` after detecting the camera. It doesn't,
  for us, because rkipc only knows the SC-series sensors and ships
  iqfiles only for them (`/oem/usr/share/iqfiles/sc3336*.json`,
  `sc4336*.json`). Adding IMX708 there is a separate workstream:
  generate a tuning JSON, teach rkipc to recognise the sensor, wire
  it into the AE/AWB/ISP pipeline. Not a blocker for raw V4L2 capture.
- **CMA fragmentation.** `CmaFree` reports 0 kB even with only 12 kB
  allocated. Capture works regardless (rkcif is allocating from
  somewhere else), but it's odd and worth understanding before
  pushing concurrent buffers.
- **Signal integrity.** The CRC noise floor is the obvious thing to
  fix next if image quality matters. A real FPC adapter board, or a
  shorter / shielded harness, should make it disappear.

---

## File map

| Path | What changed |
|---|---|
| [`sysdrv/source/kernel/drivers/media/i2c/imx708.c`](../../sysdrv/source/kernel/drivers/media/i2c/imx708.c) | Test-pattern menu fix, `g_frame_interval` op, drop `CROP_BOUNDS`, full canonical register tables, corrected pixel-rate / HMAX / VMAX. |
| [`sysdrv/source/kernel/drivers/media/i2c/Kconfig`](../../sysdrv/source/kernel/drivers/media/i2c/Kconfig), [`Makefile`](../../sysdrv/source/kernel/drivers/media/i2c/Makefile) | Already-present `VIDEO_IMX708` declarations. |
| [`sysdrv/source/kernel/arch/arm/boot/dts/rv1103-luckfox-pico-ipc.dtsi`](../../sysdrv/source/kernel/arch/arm/boot/dts/rv1103-luckfox-pico-ipc.dtsi) | Already-present `imx708@1a` node + `csi_dphy_input3` endpoint. |
| [`sysdrv/source/kernel/arch/arm/configs/luckfox_rv1106_linux_defconfig`](../../sysdrv/source/kernel/arch/arm/configs/luckfox_rv1106_linux_defconfig) | `CONFIG_VIDEO_IMX708=m`. |
| [`sysdrv/drv_ko/insmod_ko.sh`](../../sysdrv/drv_ko/insmod_ko.sh) | Load `imx708.ko` before rkcif/rkisp; add `imx708` to `__rmmod_camera_sensor`. |
| [`.more-info/imx708_rpi.c`](../../.more-info/imx708_rpi.c) | Pristine canonical RPi driver, kept as the source-of-truth reference for register tables. |
| [`docs/imx708-bringup/images/`](images/) | Captured frames (correct-decode and wrong-decode for comparison). |

---

## Useful one-liners that paid off

Verify the driver bound and the subdev is in the graph:

```sh
readlink /sys/bus/i2c/devices/4-001a/driver
ls /sys/bus/i2c/devices/4-001a/video4linux/
for d in /sys/class/video4linux/v4l-subdev*; do
    [ -e "$d/name" ] && echo "$(basename $d): $(cat $d/name)"
done
```

Configure the pipeline and capture one frame:

```sh
media-ctl -d /dev/media0 --set-v4l2 \
    '"imx708 4-001a":0[fmt:SRGGB10_1X10/2304x1296]'
media-ctl -d /dev/media0 --set-v4l2 \
    '"rockchip-mipi-csi2":0[fmt:SRGGB10_1X10/2304x1296]'

v4l2-ctl -d /dev/video0 \
    --set-fmt-video=width=2304,height=1296,pixelformat=RG10 \
    --stream-mmap=1 --stream-count=1 \
    --stream-to=/tmp/frame.raw
```

Pull the frame off the board over USB-RNDIS:

```sh
scp root@172.32.0.93:/tmp/frame.raw /tmp/imx708_full.raw   # password: luckfox
```

Decode (host-side Python with NumPy + Pillow): see the snippet in
**Layer 6** above.
