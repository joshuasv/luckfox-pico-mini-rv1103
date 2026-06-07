# Feature Specification: IMX708 Software Power Control

**Feature Branch**: `001-imx708-power-control`

**Created**: 2026-06-07

**Status**: Draft

**Input**: User description: "Software power control for the IMX708 camera on Luckfox Pico Mini. Add an optional enable-gpios to the IMX708 driver/DT so the kernel can power-cycle the RPi Camera Module V3 from software, to support MIPI CSI-2 CRC-error investigation (A/B power sequencing). Correct wiring (verified on hardware 2026-06-07): the controllable line is Luckfox camera FFC pin 16 = MIPI/LVDS_RST = SoC GPIO3_C5 = gpio117, in the 1.8 V MIPI/CSI domain. A custom adapter routes camera FPC pin 17 (CAM_GPIO0 / LDO ENABLE) to Luckfox FPC pin 16. Driving it HIGH (1.8 V) powers the camera (I²C ACK at 0x1a, chip-ID 0x0708); LOW powers it off (ENXIO). 1.8 V is sufficient — no level shifter. DT: enable-gpios = <&gpio3 RK_PC5 GPIO_ACTIVE_HIGH> on the &imx708 node, Pico Mini only, optional (devm_gpiod_get_optional) so other boards/stock adapters keep working. Driver: assert ENABLE before the POR settle in imx708_power_on, deassert in imx708_power_off; lengthen the cold-start settle (~25–30 ms) since 6.2 ms is too short for a cold LDO+crystal+POR boot. Supersedes the prior imx708-enable-gpio change, which incorrectly targeted RK_PC3 (GPIO1_C3) and added an irrelevant fbtft/spi0 override — both to be dropped."

## Clarifications

### Session 2026-06-07

- Q: Should the lengthened ~25–30 ms cold-start settle apply only when the enable line is present, or unconditionally? → A: Unconditionally — this driver is specific to the RV1103/Pico Mini integration, so the longer settle applies on every power-on regardless of whether the enable line is declared.
- Q: What operator-facing mechanism triggers the off→on power-cycle for the A/B investigation? → A: The existing driver power-on/power-off lifecycle (sensor power hooks / runtime-PM exercised via stream start-stop or driver unbind/rebind); no new control surface is added.

## User Scenarios & Testing *(mandatory)*

### User Story 1 - Power-cycle the camera from software (Priority: P1)

As a firmware engineer investigating MIPI CSI-2 CRC errors on the Luckfox Pico
Mini, I need the kernel to control the camera's power-enable line so that the
IMX708 sensor is fully de-powered and re-powered as part of the driver's normal
power-on/power-off sequence. This gives a clean, reproducible cold-start of the
sensor instead of relying on a permanently-powered module that may come up in an
indeterminate state.

**Why this priority**: This is the core capability. Without software-driven
power control, the CRC-error A/B power-sequencing investigation cannot proceed,
and there is no way to guarantee a known sensor power state at probe time.

**Independent Test**: Boot the Pico Mini with the camera attached via the custom
adapter, then confirm over the serial console that the driver brings the sensor
up (I²C ACK at address 0x1a, chip-ID reads 0x0708, successful probe in `dmesg`
with no `-EIO`/`-ENODEV`) and that removing/disabling power drops the sensor off
the I²C bus (access returns ENXIO).

**Acceptance Scenarios**:

1. **Given** a Pico Mini with the camera connected through the custom adapter and
   a kernel built with this change, **When** the IMX708 driver powers the sensor
   on, **Then** the enable line is driven active, the sensor responds on I²C at
   0x1a, and the chip-ID reads 0x0708.
2. **Given** the sensor is powered on, **When** the IMX708 driver powers the
   sensor off, **Then** the enable line is driven inactive and the sensor no
   longer responds on the I²C bus (ENXIO).
3. **Given** a cold module (LDO, crystal, and power-on-reset all starting from
   unpowered), **When** the driver powers the sensor on, **Then** the post-enable
   settle delay is long enough that the first I²C transaction succeeds reliably
   (no intermittent probe failures attributable to too-short settle time).

---

### User Story 2 - Other boards and stock adapters keep working unchanged (Priority: P1)

As a maintainer of the broader Luckfox Pico SDK (12+ board variants), I need this
change to be inert on any board or wiring setup that does not have the custom
power-enable wiring, so that adding software power control for the Pico Mini does
not regress cameras on other boards or on the stock adapter.

**Why this priority**: The SDK builds many variants from shared sources. A change
that is not optional-by-default would silently break cameras elsewhere, which is
unacceptable per the project's backward-compatibility requirement.

**Independent Test**: Build and run on a configuration where the enable-gpios
property is absent (any board other than the Pico Mini, or the Pico Mini with a
stock adapter), and confirm the IMX708 driver behaves exactly as it did before
this change — the camera probes and operates as before.

**Acceptance Scenarios**:

1. **Given** a board whose device tree does not declare the camera enable line,
   **When** the IMX708 driver probes, **Then** it operates with its prior
   power-on/power-off behavior and does not fail because the enable line is
   missing.
2. **Given** the enable line is declared only on the Pico Mini board-level
   configuration, **When** other variants are built from the same sources,
   **Then** their device trees and camera behavior are unaffected.

---

### User Story 3 - Reproducible A/B power sequencing for CRC investigation (Priority: P2)

As an engineer running the CRC-error investigation, I need the camera's power
state to be deterministically tied to a software-controlled sequence so that I
can compare behavior between a "powered through driver sequence" case and a
"cold cycle" case and attribute CRC errors to power/timing rather than to an
unknown initial state.

**Why this priority**: This is the motivating use case, but it builds on the P1
capability. Once software power control exists and is reliable, the A/B
comparison is an operational use of it rather than a separate feature.

**Independent Test**: Perform repeated power-on/power-off cycles via the driver
sequence on-device and confirm the sensor reliably re-enumerates each cycle,
giving a repeatable baseline for the CRC comparison.

**Acceptance Scenarios**:

1. **Given** the camera is up, **When** the driver's existing power-off then
   power-on lifecycle runs (via stream stop/start or driver unbind/rebind — no
   new control surface), **Then** the sensor re-enumerates and is usable again
   without a board reboot.

---

### Edge Cases

- **Cold vs. warm start**: A module that was just powered off may settle faster
  than one that is fully cold (LDO, crystal, and power-on-reset all from zero).
  The settle delay MUST accommodate the slower cold-start case so first-access
  reliability does not depend on prior power history.
- **Property present but line not actually wired**: If a configuration declares
  the enable line but the hardware is not wired for it, the driver will toggle a
  pin that does nothing; this is acceptable as a misconfiguration but MUST NOT
  crash the driver or block probe.
- **Property absent**: The driver MUST treat the enable line as optional and
  continue with prior behavior when it is not declared.
- **Repeated/interleaved power cycles**: Rapid off/on cycling MUST NOT leave the
  sensor in a wedged state that requires a full board reboot to recover.

## Requirements *(mandatory)*

### Functional Requirements

- **FR-001**: The camera driver MUST support an optional device-tree-declared
  power-enable line that, when present, is driven to the active state as part of
  powering the sensor on and to the inactive state as part of powering the sensor
  off.
- **FR-002**: When the power-enable line is NOT declared, the driver MUST retain
  its prior power-on/power-off behavior unchanged and MUST NOT fail probe due to
  the missing line.
- **FR-003**: The power-enable line MUST be asserted before the sensor's
  power-on-reset settle wait, so the sensor has power for the full settle window
  before first access.
- **FR-004**: The post-power-on settle delay MUST be long enough to accommodate a
  fully cold module (cold LDO, crystal start-up, and power-on-reset) — on the
  order of 25–30 ms — replacing the previously-used delay that was too short for
  a cold boot. This lengthened settle applies unconditionally on every power-on,
  whether or not the enable line is declared, because this driver path is
  specific to the RV1103/Pico Mini integration.
- **FR-005**: The power-enable declaration MUST be scoped to the Luckfox Pico
  Mini board only, leaving all other board variants' device trees and camera
  behavior unchanged.
- **FR-006**: When the sensor is powered off via the driver sequence, the sensor
  MUST drop off the I²C bus (subsequent access returns the "no such device"
  error), confirming power was actually removed.
- **FR-007**: When the sensor is powered on via the driver sequence, the sensor
  MUST acknowledge on I²C at its expected address and report the expected
  chip identity.
- **FR-008**: The change MUST be reversible to the known-good baseline, with a
  documented revert path (which files/hunks to drop and how to rebuild/reflash).
- **FR-009**: The non-obvious hardware semantics of the enable line MUST be
  documented in-tree (inline at the point of use and in a bring-up note),
  including that the controlled line is an LDO-enable repurposed from a line
  labeled as a reset, its I/O-voltage domain, the custom-adapter wiring, and the
  "this only works with the custom adapter" precondition.
- **FR-010**: This change MUST supersede and remove the prior superseded change:
  the incorrect target-line assignment and the unrelated display/SPI override
  MUST both be dropped so the baseline is clean before this change is applied.
- **FR-011**: The enable line MUST ride the driver's existing power-on/power-off
  lifecycle hooks. No new operator-facing control surface (e.g. a dedicated
  sysfs/debugfs toggle) is in scope; power cycling for the A/B investigation is
  driven by the normal sensor power lifecycle (stream stop/start or driver
  unbind/rebind).

### Key Entities *(include if feature involves data)*

- **Camera power-enable line**: A board-level signal that gates power to the
  camera module. Verified attributes: it is the line exposed on the Luckfox
  camera FFC connector that the custom adapter routes from the camera module's
  LDO-enable pin; it lives in the 1.8 V MIPI/CSI I/O-voltage domain; active state
  = powered, inactive state = unpowered. Driving it at 1.8 V is sufficient to
  enable the module (no level shifter required).
- **Camera sensor (IMX708)**: The RPi Camera Module V3 image sensor whose
  power-on/power-off lifecycle the driver manages. Observable identity: responds
  on I²C at address 0x1a, chip-ID 0x0708 when powered.
- **Board configuration (Pico Mini)**: The board-scoped device-tree configuration
  that declares the enable line; the only configuration in scope for this change.

## Success Criteria *(mandatory)*

### Measurable Outcomes

- **SC-001**: On the Pico Mini with the custom adapter, the camera enumerates on
  the I²C bus (ACK + correct chip identity) on 100% of driver-initiated power-on
  attempts across at least 10 consecutive cold/warm cycles, with no intermittent
  failures attributable to settle timing.
- **SC-002**: A driver-initiated power-off removes the sensor from the I²C bus
  (access fails as "no such device") on 100% of attempts, demonstrating real loss
  of power rather than a logical disable.
- **SC-003**: On a configuration where the enable line is not declared, the
  camera is functionally identical to the pre-change baseline — it probes and
  operates exactly as before, with no failures; the only permitted difference is
  the marginally longer power-on settle (FR-004), verified on-device.
- **SC-004**: The full power-off → power-on cycle restores a usable sensor
  without a board reboot in 100% of trials over at least 10 cycles.
- **SC-005**: The investigation team can run an A/B power-sequencing comparison
  using only software control, with no manual cable reseating required between
  trials.
- **SC-006**: A new maintainer can determine the enable line's true function,
  voltage domain, adapter wiring, and precondition from in-tree documentation
  alone, without re-deriving it from the schematic.

## Assumptions

- The custom adapter (routing the camera module's LDO-enable pin to the Luckfox
  camera FFC line) is present for the Pico Mini scenario; stock adapters do not
  have this wiring, which is why the enable line is optional-by-default.
- The verified hardware facts from 2026-06-07 (controllable line, voltage domain,
  active state powers the module, 1.8 V sufficient, chip responds at 0x1a /
  chip-ID 0x0708) hold for the units under test; per project policy these are to
  be re-confirmed on-device when implemented.
- "Done" requires on-device verification over the serial console
  (`sudo minicom -D /dev/ttyUSB1`, 115200 8N1, root login) with observable proof
  (dmesg / i2c readback), per the project's non-negotiable on-device verification
  gate. Host-only compilation is necessary but not sufficient.
- The prior superseded change is to be reverted to the known-good baseline rather
  than patched in place, so this feature starts from a clean baseline.
- The exact settle-delay value within the 25–30 ms range will be confirmed
  empirically on-device; the requirement is reliable cold-start, not a specific
  millisecond count.
