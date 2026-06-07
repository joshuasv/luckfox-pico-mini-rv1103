# Phase 1 Data Model: IMX708 Software Power Control

This feature has no persisted data. The "entities" are hardware/driver state
objects and their state transitions. Captured here for traceability to the spec.

## Entity: Camera power-enable line

The board signal that gates power to the camera module.

| Attribute | Value / Type | Source |
|-----------|--------------|--------|
| SoC ball | GPIO3_C5 | schematic + sibling DT nodes |
| DT phandle/spec | `<&gpio3 RK_PC5 GPIO_ACTIVE_HIGH>` | DT |
| sysfs line | `gpio117` (bank3 C=2 → 3*32 + 2*8 + 5) | on-device |
| I/O-voltage domain | 1.8 V MIPI/CSI | on-device (1.7 V measured) |
| Connector path | camera FPC pin 17 (CAM_GPIO0/LDO EN) → Luckfox FFC pin 16 | custom adapter |
| Driver descriptor | `struct gpio_desc *enable_gpio` (in `struct imx708`) | new field |
| DT consumer name | `enable` (`devm_gpiod_get_optional(dev, "enable", …)`) | new |
| Presence | Optional — absent on other boards/stock adapters | FR-002, FR-005 |

**States**: `ABSENT` (property not declared → no-op, prior behavior) ·
`ASSERTED` (HIGH, module powered) · `DEASSERTED` (LOW, module unpowered).

## Entity: Camera sensor (IMX708)

The RPi Camera Module V3 image sensor managed by the driver.

| Attribute | Value | Source |
|-----------|-------|--------|
| I²C bus | i2c (camera bus; node `imx708@1a`) | DT dtsi line 264 |
| I²C address | 0x1a | DT / on-device |
| Chip-ID register | 0x0016 (`IMX708_REG_CHIP_ID`) | driver line 43 |
| Chip-ID value | 0x0708 (`IMX708_CHIP_ID`) | driver line 44 |
| Observable when powered | ACK at 0x1a, chip-ID 0x0708, probe OK in dmesg | FR-007 |
| Observable when unpowered | I²C access → ENXIO (off the bus) | FR-006 |

## Entity: Board configuration (Pico Mini)

The only board in scope; declares the enable line.

| Attribute | Value | Source |
|-----------|-------|--------|
| Board DTS | `rv1103g-luckfox-pico-mini.dts` | repo |
| Includes shared dtsi | `rv1103-luckfox-pico-ipc.dtsi` (line 10) | repo |
| Override mechanism | `&imx708 { enable-gpios = …; };` board-level node | new |
| Out of scope | every other variant (no override, no behavior change) | FR-005 |

## State transitions (power lifecycle)

```
        probe / runtime-resume                stream-stop / runtime-suspend
ABSENT ────────(no-op, settle)───────► running ──────────(no-op)──────────► standby
                                          │
DEASSERTED ─ imx708_power_on() ─► assert ─┤  ASSERTED + ~25–30 ms settle
                                          ▼
ASSERTED ─── imx708_power_off() ─► deassert ─► DEASSERTED  (sensor leaves I²C bus)
```

- **power_on**: assert enable (if present) → wait ~25–30 ms (unconditional) →
  return. First access (`identify_module`) must now succeed.
- **power_off**: deassert enable (if present) → return. Sensor drops off the bus.
- A full **off→on cycle** (FR US3 / SC-004) must restore a usable sensor without
  a board reboot.

## Validation rules (from requirements)

- The driver MUST NOT fail probe when the line is `ABSENT` (FR-002).
- Assert MUST precede the settle wait (FR-003).
- Settle MUST be ~25–30 ms and applies on every power-on (FR-004, clarification).
- Off MUST produce real loss of power, evidenced by ENXIO (FR-006, SC-002).
- On MUST produce ACK + correct chip-ID (FR-007, SC-001).
