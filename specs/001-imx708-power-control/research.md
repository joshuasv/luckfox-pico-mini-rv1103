# Phase 0 Research: IMX708 Software Power Control

All open questions were resolved from the verified hardware facts, the
clarification session, and direct inspection of the current sources. No
`NEEDS CLARIFICATION` items remain.

## Decision 1 — Controlled line: GPIO3_C5 (RK_PC5 / gpio117), active-high enable

- **Decision**: Drive SoC GPIO3_C5 (`<&gpio3 RK_PC5 GPIO_ACTIVE_HIGH>`,
  sysfs `gpio117`) HIGH to power the module, LOW to remove power.
- **Rationale**:
  - On-device verification (2026-06-07): HIGH (1.8 V) → I²C ACK at 0x1a, chip-ID
    reads 0x0708; LOW → ENXIO. 1.8 V is sufficient; no level shifter.
  - Schematic-level corroboration: sibling sensor nodes in the shared dtsi
    (`smartsens,sc3336` line 186, `sc4336` line 207, `sc530ai` line 228) already
    declare `pwdn-gpios = <&gpio3 RK_PC5 GPIO_ACTIVE_HIGH>`. GPIO3_C5 is the
    established camera power-control line on this board family — not a repurposed
    pin we are inventing.
  - The custom adapter routes camera module FPC pin 17 (CAM_GPIO0 / LDO ENABLE)
    to Luckfox camera FFC pin 16 (= GPIO3_C5, labelled MIPI/LVDS_RST). The label
    "RST" is misleading: the line we actually control is the module's LDO enable.
- **Alternatives considered**:
  - RK_PC3 / GPIO1_C3 — the **prior superseded** target; wrong pin, proven
    incorrect on-device. Rejected and already reverted.
  - A board 3V3 rail or host-side regulator — not individually controllable from
    software on this wiring; rejected.

## Decision 2 — Optional binding via `devm_gpiod_get_optional`, board-scoped

- **Decision**: Acquire the line with
  `devm_gpiod_get_optional(dev, "enable", GPIOD_OUT_LOW)` in probe; declare
  `enable-gpios` ONLY in `rv1103g-luckfox-pico-mini.dts` via a `&imx708 { … }`
  override. The shared `rv1103-luckfox-pico-ipc.dtsi` is untouched.
- **Rationale**: Constitution III — optional-by-default so boards/adapters
  without the property keep prior behavior; board-specific wiring belongs in the
  board `.dts`, never in the shared `.dtsi` consumed by other IPC variants.
  `GPIOD_OUT_LOW` requests the line as an output initially deasserted (powered
  off), so `imx708_power_on()` performs the first assert.
- **Alternatives considered**:
  - `devm_gpiod_get` (non-optional) — would fail probe on any board lacking the
    property; violates III. Rejected.
  - Adding the property to the shared dtsi — would push board-specific wiring
    onto sibling boards; violates III. Rejected.
  - Reusing the `pwdn-gpios` name like the sibling sensors — the user explicitly
    chose `enable-gpios` (active-high = enabled) to express LDO-enable semantics
    rather than power-down semantics. Kept `enable-gpios`.

## Decision 3 — Assert before POR settle; lengthen settle to ~25–30 ms

- **Decision**: In `imx708_power_on()`, assert the enable line (if present) THEN
  `usleep_range()` for ~25–30 ms before returning; in `imx708_power_off()`,
  deassert the line. Replace the existing `usleep_range(6200, 7200)`.
- **Rationale**: A cold module must bring up its LDO, 24 MHz crystal, and POR
  from fully unpowered; 6.2 ms (sized for a warm/always-on board) is too short
  and causes intermittent first-access failures. The enable must be asserted
  before the settle so the module has power for the full window. Per the
  clarification, the longer settle applies unconditionally (single code path;
  this driver path is RV1103/Pico-Mini-specific).
- **Open/empirical**: exact value within 25–30 ms is tuned on-device — pick the
  smallest value that yields 100% enumeration across ≥10 cold/warm cycles.
- **Alternatives considered**:
  - Gating the longer settle on `enable-gpios` presence — rejected per
    clarification (see plan Complexity Tracking).
  - A fixed very-long delay (e.g. 100 ms) — needlessly slows every power-on;
    rejected in favor of the smallest reliable value.

## Decision 4 — Power lifecycle trigger = existing driver hooks (no new control surface)

- **Decision**: The enable line rides the existing `imx708_power_on/off` hooks
  (called from probe and wired as `SET_RUNTIME_PM_OPS`). No sysfs/debugfs toggle
  is added. The A/B power cycle is exercised via the normal sensor power
  lifecycle (stream stop/start, or driver unbind/rebind, or runtime-PM autosuspend
  on stream stop).
- **Rationale**: Smallest, most reversible change (Constitution IV); clarified
  decision (Session 2026-06-07). For an explicit on-bench cycle the operator can
  also toggle `gpio117` directly via sysfs, which is how the line was first
  verified.
- **Alternatives considered**: dedicated runtime control surface — out of scope.

## Decision 5 — Accessing the gpiod from the `struct device *`-typed power hooks

- **Decision**: `imx708_power_on/off(struct device *dev)` recover the driver
  state via `i2c_get_clientdata(to_i2c_client(dev))` → `to_imx708(sd)`, then use
  `imx708->enable_gpio`. Store the descriptor as a new `struct gpio_desc
  *enable_gpio;` field in `struct imx708` (line 340).
- **Rationale**: The power hooks take `struct device *` (runtime-PM signature),
  not the `imx708` struct. The subdev is initialized (`v4l2_i2c_subdev_init`,
  probe line 1052) before the first `imx708_power_on()` call (line 1059), so the
  clientdata→imx708 lookup is valid at every call site. The gpiod must be acquired
  in probe **before** that first `imx708_power_on()`.
- **Alternatives considered**: passing the gpiod through a global/static —
  rejected (multi-instance-unsafe, un-idiomatic).

## Decision 6 — Document the non-obvious; correct the stale header comment

- **Decision**: Update the `imx708.c` header block (lines 7–10, currently
  "No power supply control: camera board LDOs always enabled") and the
  `imx708_power_on` comment (lines 711–717) to reflect the optional enable line;
  add/keep the bring-up note `docs/imx708-enable-gpio-wiring.md` capturing the
  full mapping (SoC ball → sysfs gpio → connector pin → voltage domain), adapter
  wiring, and the "custom adapter only" precondition.
- **Rationale**: Constitution V (camera onboarding is a first-class documentation
  target). The existing comment is now actively misleading for the Pico Mini.
