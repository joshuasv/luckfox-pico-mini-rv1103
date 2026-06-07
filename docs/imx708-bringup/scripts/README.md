# IMX708 capture & decode helper scripts

Host-side tooling used to capture a raw frame from the IMX708 (RPi Camera Module
V3) on the Luckfox Pico Mini and turn it into a viewable image. Companion to
[`../README.md`](../README.md), which explains the driver bring-up and the
packed-RAW10 format in detail.

These run on the **host** (laptop), not on the board. They need Python 3 with
`numpy`, `Pillow`, `paramiko`, and `pyserial`.

## Two transport paths

The board is a USB gadget exposing both a serial console and a USB-RNDIS network
interface.

| Path | When to use | Speed for a 3.98 MB frame |
|------|-------------|----------------------------|
| **Network (SSH/SFTP)** | board reachable over USB-RNDIS (default `172.32.0.93`, pw `luckfox`) | ~0.6 s |
| **Serial console** | before networking is up / fallback | ~8 min (base64 @ 115200) |

To bring up the network on the host once (board side is automatic):

```sh
sudo ip addr add 172.32.0.100/16 dev <usb-rndis-iface>   # e.g. enxXXXXXXXXXXXX
ping 172.32.0.93
```

## Typical run (network path)

```sh
# 1. capture one frame on the board and pull it to the host
python3 capture_over_ssh.py --out /tmp/imx708_capture/frame.raw

# 2. decode packed RAW10 -> PNG/JPG next to the .raw
python3 decode_raw10.py /tmp/imx708_capture/frame.raw
#   -> frame_gray.png  (full-res grayscale, best for judging the scene)
#   -> frame_color.png / frame_color.jpg  (half-res demosaiced)
```

## Files

| File | Role |
|------|------|
| `capture_over_ssh.py` | SSH into the board, run the v4l2 capture pipeline, SFTP the raw frame back. |
| `decode_raw10.py` | Unpack MIPI RAW10 (4px/5B, BPL 3072) and write grayscale + demosaiced images. |
| `serial_console.py` | Non-interactive serial-console driver (login + run commands); fallback when no network. |

## Notes

- The capture uses the 2x2-binned **2304x1296 SRGGB10** mode; `/dev/video0`
  delivers it as **packed** `RG10` (BPL 3072), which is why a naive 16-bit
  reshape looks wrong. See `../README.md` Layer 6.
- Expect speckle in the image: the jumper-wire MIPI harness throws MIPI CRC
  errors at 900 Mbps/lane. That is a signal-integrity limit of the wiring, not a
  driver/sensor fault. A shielded FPC adapter board removes it.
- No white balance / color matrix is applied, so colors are off (green-heavy).
  That is an ISP-layer concern, out of scope for "is the sensor producing
  frames?" — the grayscale view is the honest one.
