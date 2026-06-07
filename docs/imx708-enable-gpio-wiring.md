# IMX708 Software Power Control — Enable-GPIO Wiring

Bring-up note for the optional `enable-gpios` software power control added to the
IMX708 sensor driver on the **Luckfox Pico Mini (RV1103)**. Records the
non-obvious hardware mapping so the change is maintainable in-tree
(Constitution Principle V).

> **Precondition: custom adapter only.** This applies to a custom camera adapter
> that breaks out the module's LDO-enable to a host GPIO. On a stock RPi Camera
> V3 adapter the line is not wired; the DT property is then absent and the driver
> is a no-op on this path (only the settle delay is longer).

## Signal mapping

| Hop | Value |
|-----|-------|
| SoC ball | **GPIO3_C5** (`RK_PC5`) |
| sysfs line | **gpio117** — bank3, C=2 → `3*32 + 2*8 + 5 = 117` |
| DT specifier | `<&gpio3 RK_PC5 GPIO_ACTIVE_HIGH>` |
| I/O-voltage domain | **1.8 V** MIPI/CSI bank (≈1.7–1.8 V measured at the pin) |
| Luckfox connector | **FFC pin 16** |
| Camera connector | **camera FPC pin 17** (CAM_GPIO0 / LDO ENABLE) |
| Adapter routing | camera FPC pin 17 → Luckfox FFC pin 16 (GPIO3_C5) |

**Semantics:** the line is the camera module's **LDO-enable**, not a reset.
- HIGH (≈1.8 V) → module LDOs on → sensor powered → I²C ACK at **0x1a**,
  chip-ID **0x0708**.
- LOW (0 V) → module unpowered → I²C access to 0x1a fails with **ENXIO**.

The 1.8 V domain is sufficient to drive the enable input; no level shift needed.

> Note: GPIO3_C5 is the shared camera power/pwdn line on this SoC (the sibling
> sensor nodes `sc3336`/`sc4336`/`sc530ai` in `rv1103-luckfox-pico-ipc.dtsi` use
> the same `<&gpio3 RK_PC5 GPIO_ACTIVE_HIGH>` as their power-control line). Only
> one camera is populated at a time, so reuse for the IMX708 enable is correct.

## Driver / DT touch points

- Driver: `sysdrv/source/kernel/drivers/media/i2c/imx708.c`
  - `struct imx708.enable_gpio` (`struct gpio_desc *`)
  - `devm_gpiod_get_optional(dev, "enable", GPIOD_OUT_LOW)` in `imx708_probe()`
  - assert in `imx708_power_on()` before a ~25 ms settle; deassert in
    `imx708_power_off()`
- Board DT (override only): `arch/arm/boot/dts/rv1103g-luckfox-pico-mini.dts`
  - `&imx708 { enable-gpios = <&gpio3 RK_PC5 GPIO_ACTIVE_HIGH>; };`
- Shared `rv1103-luckfox-pico-ipc.dtsi` is **not** modified (keeps other
  variants / stock adapters unchanged).

## On-device evidence

Verified 2026-06-07 on the Pico Mini with the custom adapter:
- HIGH → I²C ACK at 0x1a, chip-ID **0x0708**, clean probe in `dmesg`.
- LOW → I²C access to 0x1a returns **ENXIO** (sensor off the bus).

Record the final dmesg line, `i2cdetect`/`i2cget` readback, the chosen settle
value, and the ≥10-cycle off→on log in the PR per Constitution Principle I.
