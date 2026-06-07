#!/usr/bin/env python3
"""Capture one IMX708 RAW10 frame on the Luckfox over SSH, then pull it to the host.

Preferred path when the board is reachable over USB-RNDIS networking (default
172.32.0.93, password "luckfox"). Runs the v4l2 capture pipeline on the board
via SSH and copies the raw frame back via SFTP -- no serial console needed.

The capture pipeline mirrors docs/imx708-bringup/README.md: stop the auto IPC
app, set the binned 2304x1296 SRGGB10 format on the sensor + CSI-2 subdevs, then
grab a single mmap frame from /dev/video0 as packed RG10.

Requires: pip/apt "paramiko" on the host.

Usage:
  python3 capture_over_ssh.py --out /tmp/imx708_capture/frame.raw
  python3 capture_over_ssh.py --host 172.32.0.93 --password luckfox
Then decode:
  python3 decode_raw10.py /tmp/imx708_capture/frame.raw
"""
import argparse, hashlib, os, time
import paramiko

CAPTURE = r'''
RkLunch-stop.sh 2>/dev/null
media-ctl -d /dev/media0 --set-v4l2 '"imx708 4-001a":0[fmt:SRGGB10_1X10/2304x1296]'
media-ctl -d /dev/media0 --set-v4l2 '"rockchip-mipi-csi2":0[fmt:SRGGB10_1X10/2304x1296]'
v4l2-ctl -d /dev/video0 \
    --set-fmt-video=width=2304,height=1296,pixelformat=RG10 \
    --stream-mmap=1 --stream-count=1 --stream-to=/tmp/frame.raw
md5sum /tmp/frame.raw
'''


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="172.32.0.93")
    ap.add_argument("--user", default="root")
    ap.add_argument("--password", default="luckfox")
    ap.add_argument("--remote", default="/tmp/frame.raw")
    ap.add_argument("--out", default="/tmp/imx708_capture/frame.raw")
    a = ap.parse_args()

    cli = paramiko.SSHClient()
    cli.set_missing_host_key_policy(paramiko.AutoAddPolicy())
    cli.connect(a.host, username=a.user, password=a.password, timeout=10)

    _, out, err = cli.exec_command(CAPTURE, timeout=90)
    o, e = out.read().decode(), err.read().decode()
    if o.strip():
        print(o.strip())
    if e.strip():
        print("stderr:", e.strip())

    os.makedirs(os.path.dirname(a.out) or ".", exist_ok=True)
    sftp = cli.open_sftp()
    t0 = time.time()
    sftp.get(a.remote, a.out)
    dt = time.time() - t0
    sftp.close()
    cli.close()

    data = open(a.out, "rb").read()
    print("pulled %d bytes in %.1fs  md5=%s -> %s" %
          (len(data), dt, hashlib.md5(data).hexdigest(), a.out))


if __name__ == "__main__":
    main()
