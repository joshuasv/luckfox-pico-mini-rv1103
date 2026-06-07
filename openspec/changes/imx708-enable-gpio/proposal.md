## Why

The IMX708 camera driver on Luckfox Pico Mini has no software control over the
camera's power state — `imx708.c` assumes the Raspberry Pi Camera Module V3
self-boots via its on-board RC-based POR circuit, and that RPi FPC pin 17
(CAM_GPIO0, the LDO ENABLE input) is statically tied to 3V3. This means the
camera is always powered when the board is powered, with no way to power-cycle
it from software.

This blocks two near-term needs: (1) investigation of MIPI CSI-2 CRC errors —
which a clean software power-cycle would let us reproduce and characterize, and
(2) the in-progress custom adapter board that will replace the current
"static-3V3" wire with a GPIO-driven ENABLE so we can A/B test wiring
configurations. RK_PC3 (silkscreen label "MIPI/LVDS_RST") is the natural
candidate: it is exposed on the Luckfox header and is functionally free on
Pico Mini because `&spi0` (the only consumer of RK_PC3, via the ST7789V fbtft
node) is already disabled at the board level.

## What Changes

- **IMX708 driver gains optional ENABLE GPIO support** via `enable-gpios` DT
  property, consumed with `devm_gpiod_get_optional()` so existing
  static-3V3 deployments continue to work unchanged.
- `imx708_power_on()` asserts the GPIO (if present) before the existing
  6.2–7.2 ms POR settling delay; `imx708_power_off()` deasserts it.
- **Pico Mini DTS explicitly disables the ST7789V `fbtft@0` node** under
  `&spi0` (defense-in-depth — `&spi0` itself is already disabled, but explicit
  is better than relying on parent-bus inheritance).
- **Pico Mini DTS adds an `&imx708` override** declaring
  `enable-gpios = <&gpio1 RK_PC3 GPIO_ACTIVE_HIGH>`.
- **New documentation artifact** under `docs/` describes the custom adapter
  wiring, the CRC-error investigation motivation, and the critical semantic
  note that "MIPI/LVDS_RST" on the silkscreen drives the camera-board **LDO
  ENABLE** — not a sensor reset (XCLR is generated internally on the camera
  board and is not exposed on the FPC).
- **Heavy inline documentation** is a hard requirement: driver header block,
  both power callbacks, and the DT block must explain the wiring, the
  fallback behavior, and that stock RPi adapters will not work (they tie pin
  17 to 3V3 statically).

Non-goals (explicitly out of scope):

- No changes to other board DTS files (`rv1103g-luckfox-pico.dts`,
  `rv1103g-luckfox-pico-plus.dts`, etc.) — Pico Mini only.
- No removal of the RC-POR settling delay; it remains the fallback path.
- No changes to MIPI lane configuration, ISP tuning, or sensor register tables.

## Capabilities

### New Capabilities

- `imx708-camera`: IMX708 sensor support on Luckfox Pico Mini — driver
  power-sequencing contract, optional ENABLE GPIO consumption, and board-level
  DT wiring for the Raspberry Pi Camera Module V3.

### Modified Capabilities

<!-- None — no existing specs. -->

## Impact

**Code:**
- `sysdrv/source/kernel/drivers/media/i2c/imx708.c` — add optional GPIO
  request in `imx708_probe`, toggle in `imx708_power_on`/`imx708_power_off`,
  amend header comment block.
- `sysdrv/source/kernel/arch/arm/boot/dts/rv1103g-luckfox-pico-mini.dts` —
  add `&spi0`/`fbtft@0` disable override, add `&imx708` override with
  `enable-gpios`.

**Documentation:**
- New file `docs/imx708-enable-gpio-wiring.md` (or equivalent) covering
  adapter wiring, CRC investigation context, and the LDO-ENABLE-vs-reset
  semantic gotcha.

**Hardware:**
- Requires a **custom FPC adapter** that breaks RPi pin 17 out of its
  static-3V3 tie and routes it to the Luckfox MIPI/LVDS_RST pin. Stock
  Luckfox-to-RPi adapters will continue to work with the driver because the
  GPIO is optional — but they will not gain power-control behavior.

**No impact on:**
- Other Luckfox board variants (Pico, Pico Plus, Pico Pro, Ultra, etc.) —
  they retain the static-3V3 assumption.
- MIPI bus configuration, ISP pipeline, V4L2 control surface, or any
  user-space media stack.
- The kernel ABI — `enable-gpios` is a standard DT binding name.
