#!/usr/bin/env python3
"""Drive the Luckfox serial console non-interactively (fallback when no network).

Used during bring-up before USB-RNDIS networking is configured: logs in if the
board shows a login/password prompt, then runs each command and returns its
output. Handles the board's ~60 s idle logout and avoids the classic
marker-race by making the echoed command text differ from the output marker
(echoed: `===DO""NE===`, executed output: `===DONE===`).

Default console is /dev/ttyUSB0 @ 115200, root/luckfox.

Usage:
  python3 serial_console.py "dmesg | grep -i imx708" "i2cdetect -y 4"
  python3 serial_console.py --script board_commands.sh

For a full RAW10 capture without networking, feed it the same pipeline used by
capture_over_ssh.py (RkLunch-stop -> media-ctl set-fmt -> v4l2-ctl --stream-to),
then base64 the file and read it back over the console.
"""
import argparse, re, sys, time
import serial

BAUD = 115200
MARK = '===DO""NE==='   # echoed-command form (won't match the output marker)
OUT = "===DONE==="


class Console:
    def __init__(self, port, password="luckfox", user="root"):
        self.ser = serial.Serial(port, BAUD, timeout=0.2)
        self.password, self.user = password, user

    def drain(self, t=0.6):
        end = time.time() + t
        buf = b""
        while time.time() < end:
            n = self.ser.in_waiting
            if n:
                buf += self.ser.read(n)
                end = time.time() + t
            else:
                time.sleep(0.05)
        return buf.decode(errors="replace")

    def wait_for(self, subs, timeout=15):
        buf = ""
        end = time.time() + timeout
        while time.time() < end:
            n = self.ser.in_waiting
            if n:
                buf += self.ser.read(n).decode(errors="replace")
                if any(s in buf for s in subs):
                    return buf
            else:
                time.sleep(0.05)
        return buf

    def login(self):
        self.ser.write(b"\x03\n")   # Ctrl-C clears any half-typed line
        time.sleep(0.4)
        for _ in range(10):
            b = self.drain(0.8)
            if "]#" in b:
                return True
            if "Password:" in b:
                self.ser.write((self.password + "\n").encode()); time.sleep(0.8)
            elif "login:" in b:
                self.ser.write((self.user + "\n").encode()); time.sleep(0.8)
            else:
                self.ser.write(b"\n"); time.sleep(0.3)
        return False

    def run(self, cmd, timeout=70):
        self.ser.reset_input_buffer()
        self.ser.write((cmd + " ; echo " + MARK + "$?\n").encode())
        out = self.wait_for([OUT], timeout)
        m = re.search(r"===DONE===(\d+)", out)
        rc = m.group(1) if m else "?"
        body = "\n".join(out.split(OUT)[0].split("\n")[1:]).rstrip()
        return body, rc


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", default="/dev/ttyUSB0")
    ap.add_argument("--script", help="file of commands, one per line")
    ap.add_argument("cmds", nargs="*")
    a = ap.parse_args()

    c = Console(a.port)
    print("[login]", c.login())
    cmds = a.cmds
    if a.script:
        cmds = [l.rstrip("\n") for l in open(a.script)
                if l.strip() and not l.lstrip().startswith("#")]
    for cmd in cmds:
        body, rc = c.run(cmd)
        print(f"\n$ {cmd}  (rc={rc})")
        print(body)


if __name__ == "__main__":
    main()
