## Context

The IMX708 driver at `sysdrv/source/kernel/drivers/media/i2c/imx708.c` was
adapted from `imx219.c` for the Luckfox Pico Mini B + Raspberry Pi Camera
Module V3 stack. Its header explicitly documents three hardware assumptions:

```
* No external clock: camera board provides 24 MHz crystal oscillator
* No reset GPIO:     camera board has RC-based POR circuit
* No power supply control: camera board LDOs always enabled via 3V3
```

These assumptions hold for the **stock** Luckfox-to-RPi FPC adapter, which
hard-wires the Luckfox 3V3 rail to RPi FPC pin 17 (CAM_GPIO0 = LDO ENABLE on
the camera board). The driver currently performs zero GPIO work: its
`imx708_power_on()` is just `usleep_range(6200, 7200)` to wait for the
camera-board RC POR to settle.

We are designing a **custom adapter board** to investigate persistent MIPI
CSI-2 CRC errors. One of the suspected variables is power sequencing —
specifically whether a clean software power-cycle (cutting LDO power, waiting,
re-applying) changes the error rate. To test this, we need:

1. A controllable wire between a Luckfox GPIO and RPi pin 17, replacing the
   static 3V3 tie.
2. A driver-level hook to toggle that GPIO with correct sequencing relative
   to I2C activity and MIPI streaming.

The Luckfox GPIO chosen is **RK_PC3** (silkscreen "MIPI/LVDS_RST"), because:

- It is exposed on the Pico Mini header.
- It is functionally free on Pico Mini today: its only declared consumer is
  the ST7789V `fbtft@0` node under `&spi0`, and `&spi0` is already disabled
  at the board level (`rv1103g-luckfox-pico-mini.dts:62-67`), so the fbtft
  driver never probes and never claims the line.
- It carries a misleading silkscreen label ("MIPI/LVDS_RST") — but functionally,
  routed to RPi pin 17, it drives the camera-board **LDO ENABLE**, not a
  sensor reset. The IMX708 sensor's actual XCLR is generated internally on
  the camera board by an RC POR circuit and is **not** exposed on the FPC.

## Goals / Non-Goals

**Goals:**

- Add optional `enable-gpios` consumption to the IMX708 driver, backward-
  compatible with all existing Luckfox boards (stock static-3V3 wiring).
- Wire RK_PC3 as the ENABLE GPIO on Pico Mini only, via board-level DT
  overrides — no changes to the shared `rv1103-luckfox-pico-ipc.dtsi`.
- Make the previously-implicit "fbtft is off because spi0 is off" state
  *explicit* in the Pico Mini DTS so a future maintainer (human or AI) can
  see at a glance that RK_PC3 has been deliberately repurposed.
- Capture the LDO-ENABLE-vs-reset semantic distinction in three places:
  driver header, DT comment block, and a standalone wiring doc.

**Non-Goals:**

- No changes to other board variants (Pico, Pico Plus, Pico Pro, Ultra, etc.).
- No removal of the existing 6.2–7.2 ms POR settling delay; it remains the
  fallback path for boards without `enable-gpios`.
- No reset-line support — XCLR is not exposed on the FPC, so a true "reset
  the sensor logic" hook is not physically possible without modifying the
  camera-board PCB.
- No changes to MIPI lane config, ISP tuning, V4L2 controls, or sensor
  register tables.
- No `pm_runtime` policy changes beyond what already exists.

## Decisions

### Decision 1: Use `enable-gpios` rather than `reset-gpios` or `pwdn-gpios`

**Choice:** Declare the DT property as `enable-gpios` with `GPIO_ACTIVE_HIGH`
polarity. Consume it in the driver via
`devm_gpiod_get_optional(dev, "enable", GPIOD_OUT_LOW)`.

**Rationale:**

The physical line controls the camera-board LDO ENABLE input. Driving it
high turns power on; driving it low cuts power. This is a power-enable
signal, not a logic reset.

| Binding name      | Semantically correct? | Why we picked / rejected           |
|-------------------|-----------------------|------------------------------------|
| `enable-gpios`    | accurate              | **Chosen.** Matches physical role. |
| `reset-gpios`     | misleading            | Common-but-loose convention; would imply the line resets the sensor logic, which it does not. |
| `pwdn-gpios`      | accurate-inverted     | Also valid (with `GPIO_ACTIVE_LOW`) but inverted polarity is one more thing for readers to track. |

Many in-tree camera drivers conflate these (e.g., the existing OV-series
nodes in `rv1103-luckfox-pico-ipc.dtsi` use `pwdn-gpios` for what is also
effectively a power enable). We prioritize clarity for the next reader
over consistency with the existing dtsi naming.

### Decision 2: Optional GPIO via `devm_gpiod_get_optional`

**Choice:** Use `devm_gpiod_get_optional()`. If the property is absent,
the function returns NULL (not an error), and the driver falls back to
RC-POR-only behavior.

**Rationale:**

The driver must continue to work unchanged on every other Luckfox board
variant and on stock adapters. Making the GPIO mandatory would break
all of them. The optional path is cheap: a single NULL check before each
`gpiod_set_value_cansleep()` call.

**Alternatives considered:**

- *Mandatory `devm_gpiod_get`*: rejected — would force every board to add
  a DT property or fail to probe.
- *Per-compatible-string variants* (e.g., `sony,imx708-with-enable`):
  rejected — adds taxonomy without behavior change; optional GPIO is the
  idiomatic kernel pattern.

### Decision 3: Power sequencing — assert GPIO *before* POR delay

**Choice:** In `imx708_power_on()`:

```c
if (imx708->enable_gpio)
    gpiod_set_value_cansleep(imx708->enable_gpio, 1);
usleep_range(6200, 7200);  /* POR settling */
```

In `imx708_power_off()`:

```c
if (imx708->enable_gpio)
    gpiod_set_value_cansleep(imx708->enable_gpio, 0);
```

**Rationale:**

The 6.2–7.2 ms delay was originally sized for the RC POR alone. When ENABLE
is driven via GPIO, that same window also covers the LDO ramp time (typical
LDO turn-on is ~500 µs–1 ms; well within 6.2 ms). Keeping a single combined
delay avoids splitting the timing into two stages.

I2C must not be attempted before the delay elapses — the existing driver
already respects this because all register access happens after
`imx708_power_on()` returns.

**Alternatives considered:**

- *Separate LDO-ramp delay + POR delay*: rejected as over-engineering;
  the existing 6.2 ms window subsumes the LDO ramp comfortably.
- *Defer assertion to `pm_runtime_resume`*: rejected — `power_on` is already
  the runtime-PM resume callback (see `imx708_pm_ops`), so this *is* the
  resume hook. No change needed.

### Decision 4: Explicit `fbtft@0 { status = "disabled"; }` even though `&spi0` is disabled

**Choice:** Add an explicit override in `rv1103g-luckfox-pico-mini.dts`:

```dts
&spi0 {
    /* RK_PC3 has been repurposed as the IMX708 ENABLE GPIO.
     * The parent &spi0 is already disabled at the board level (above),
     * so fbtft@0 would not probe anyway — but this explicit disable
     * makes the RK_PC3 ownership story legible to future readers.
     */
    fbtft@0 {
        status = "disabled";
    };
};
```

**Rationale:**

Today, `&spi0 { status = "disabled"; }` is sufficient to prevent the fbtft
from probing. But a future change that re-enables SPI0 (for some other
peripheral like a real spidev consumer) would also re-enable the fbtft
node — silently reclaiming RK_PC3 and creating a runtime GPIO-busy error
that is hard to diagnose. The explicit disable is **defense in depth**.

**Alternative considered:**

- *`/delete-node/ fbtft@0;`*: rejected — `/delete-node/` is more aggressive
  and removes the node from the DT entirely, which would silently mask any
  future regression if the dtsi adds new properties to that node. `status =
  "disabled"` is the milder, more idiomatic kernel pattern.

### Decision 5: Polarity is `GPIO_ACTIVE_HIGH`

**Choice:** Declare `enable-gpios = <&gpio1 RK_PC3 GPIO_ACTIVE_HIGH>`.

**Rationale:**

The camera-board LDO ENABLE pins are active-high (assert HIGH → LDOs on).
Driving the Luckfox GPIO directly to the LDO ENABLE means HIGH = on, LOW =
off. Active-high matches the physical signal and avoids per-callback
inversion logic in the driver.

## Risks / Trade-offs

**Risk 1: User flashes the new firmware on a stock adapter board** → driver
probes normally (optional GPIO), but the GPIO toggle has no physical effect
because the camera is wired to static 3V3 anyway. Symptom: no apparent
behavior change. **Mitigation:** documentation in three places (driver
header, DT comment, standalone wiring doc) explicitly states that this
change requires a custom adapter.

**Risk 2: Future change re-enables `&spi0` for an unrelated reason** → without
the explicit `fbtft@0` disable, the fbtft driver would probe and claim
RK_PC3, conflicting with the IMX708 driver's request. **Mitigation:** the
explicit `fbtft@0 { status = "disabled"; }` override blocks this.

**Risk 3: MIPI receiver gets confused if LDOs cycle while D-PHY is up** →
cycling the camera while streaming could leave the CSI controller in a bad
state. **Mitigation:** the standard contract for `power_on`/`power_off` is
that they are called outside an active stream (V4L2 pipeline must be stopped
first). The existing driver already enforces this. Document explicitly in
the wiring doc that users should `v4l2-ctl --stream-mmap=0` before toggling.

**Risk 4: Voltage mismatch between Luckfox 3V3 GPIO and RPi camera-board LDO
ENABLE input** → Luckfox GPIO output is 3.3 V CMOS push-pull. RPi Camera
Module V3 LDO ENABLE pins are CMOS inputs that accept logic levels well
within the 1.8–3.3 V range. **Mitigation:** none needed; confirmed safe.
Document in the wiring doc for completeness.

**Risk 5: User-space tooling races with kernel GPIO ownership** → if a user
runs `gpioset gpiochip1 19=0` (mapping for GPIO1_C3) while the IMX708
driver is loaded, the kernel will reject it because `devm_gpiod_get_optional`
has already requested the line. **Mitigation:** this is correct behavior;
document the unbind-driver-first recipe in the wiring doc for users who
want to manually drive the GPIO.

**Trade-off: Single-board scope** → Pico Mini only. Other boards do not
get power control unless their DTS is updated separately. This is
deliberate (see Non-Goals) and reflects the current hardware reality —
only Pico Mini has a candidate free GPIO routed near the camera FPC.

## Migration Plan

**Deploy:**

1. Apply driver patch — fully backward-compatible, no DT change required for
   other boards to keep working.
2. Apply Pico Mini DTS patch — adds two override blocks.
3. Rebuild kernel + DTBs via the standard `./build.sh kernel` flow.
4. Flash to Pico Mini.
5. Verify boot: `dmesg | grep imx708` should show probe success and a log
   line indicating the ENABLE GPIO was acquired.

**Rollback:**

- *Software-only*: revert the DTS commit (driver change is inert without the
  DT property). Kernel rebuild + reflash.
- *Hardware*: if the custom adapter exhibits unrelated issues, swap back to
  a stock adapter — driver still probes, behavior reverts to RC-POR-only
  with the GPIO toggle having no effect.

## Open Questions

- **None blocking implementation.** Future investigation may want to
  characterize the LDO ramp time precisely with a scope and tune the
  `usleep_range` accordingly, but the current 6.2–7.2 ms window has
  comfortable margin and does not need changing for this scope.
