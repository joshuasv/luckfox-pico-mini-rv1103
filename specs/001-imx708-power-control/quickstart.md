# Quickstart: IMX708 Software Power Control

Build, flash, and verify the optional `enable-gpios` software power control for
the IMX708 on the Luckfox Pico Mini. **Completion requires on-device proof**
(Constitution Principle I) — a green host build is necessary but not sufficient.

## Prerequisites

- Luckfox Pico Mini with the RPi Camera Module V3 attached via the **custom
  adapter** (camera FPC pin 17 / LDO ENABLE → Luckfox FFC pin 16 = GPIO3_C5).
- Serial console: `sudo minicom -D /dev/ttyUSB1` (115200 8N1, root login).
  Confirm the live `/dev/ttyUSB*` first — the adapter may re-enumerate.
- Board selected via `./build.sh lunch` for the Pico Mini.
- Baseline confirmed clean of the superseded change (no RK_PC3 / fbtft override).

## Build & flash

```bash
# from repo root
./build.sh kernel          # builds kernel + DTB
./build.sh firmware        # packages flashable images
./rkflash.sh               # flash via USB (upgrade_tool)
```

## Verify on-device (paste evidence into the task/PR)

Open the console: `sudo minicom -D /dev/ttyUSB1`

1. **Probe / power-on (Contract B1, SC-001)**

   ```sh
   dmesg | grep -i imx708
   # expect: "IMX708 detected (chip ID 0x0708)", successful probe, no -EIO/-ENODEV
   i2cdetect -y -r <cam_bus>      # expect 1a present
   ```

2. **Enable line is asserted when powered (Contract B5)**

   ```sh
   # gpio117 = bank3(C=2): 3*32 + 2*8 + 5
   cat /sys/class/gpio/gpiochip*/base       # find chip base, derive line
   # measure ~1.8 V at the pin with a multimeter when powered
   ```

3. **Power-off drops the sensor (Contract B2, SC-002)**

   ```sh
   # exercise the driver power-off path (e.g. stop the stream / unbind), then:
   i2cget -y <cam_bus> 0x1a 0x00     # expect failure: ENXIO (no such device)
   ```

4. **Full off→on cycle, no reboot (Contract B3, SC-004)**

   Run the power-off then power-on lifecycle (stream stop/start, or driver
   unbind/rebind) ≥10 times; the sensor must re-enumerate every cycle.

5. **Cold-start reliability (FR-004, SC-001)**

   Fully power-cycle the board cold and confirm first-probe enumeration succeeds.
   If intermittent, increase the settle within the 25–30 ms band and re-test;
   record the smallest value giving 100% success over ≥10 cycles.

6. **Backward-compat sanity (Contract B4, SC-003)** — optional but recommended

   On a build without the `enable-gpios` override (or a stock adapter), confirm
   the camera still probes and operates as before.

## Revert path (Constitution IV)

- DT: remove the `&imx708 { enable-gpios = … };` block from
  `rv1103g-luckfox-pico-mini.dts`.
- Driver: drop the `enable_gpio` field, the `devm_gpiod_get_optional` call in
  probe, the assert/deassert in `imx708_power_on/off`, and restore the prior
  `usleep_range(6200, 7200)` settle.
- Rebuild (`./build.sh kernel firmware`) and reflash to return to the known-good
  baseline (`checkpoint: IMX708 end-to-end capture working`).

## Definition of done

All Contract B rows observed on-device with evidence recorded; other-board
behavior unchanged; non-obvious wiring documented in-tree
(`docs/imx708-enable-gpio-wiring.md` + inline comments).
