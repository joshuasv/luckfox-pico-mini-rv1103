## ADDED Requirements

### Requirement: Driver SHALL support an optional ENABLE GPIO

The IMX708 driver SHALL consume an `enable-gpios` device-tree property using
`devm_gpiod_get_optional()`. The property MUST be optional so that boards
relying on the camera-board RC-based POR plus a static 3V3 ENABLE wire continue
to probe and operate without modification.

#### Scenario: Driver probes with enable-gpios declared

- **WHEN** the IMX708 node in the device tree contains
  `enable-gpios = <&gpio1 RK_PC3 GPIO_ACTIVE_HIGH>`
- **THEN** `imx708_probe()` SHALL successfully acquire the GPIO descriptor as
  output-low and store it in the driver's per-instance context
- **AND** the driver SHALL log at info level that an ENABLE GPIO was acquired

#### Scenario: Driver probes without enable-gpios declared

- **WHEN** the IMX708 node in the device tree omits `enable-gpios`
- **THEN** `imx708_probe()` SHALL still complete successfully
- **AND** `imx708_power_on()` SHALL fall back to the existing 6.2–7.2 ms POR
  settling delay only (no GPIO toggling)

### Requirement: Driver SHALL assert ENABLE before POR settling

When an ENABLE GPIO is present, `imx708_power_on()` SHALL drive it to its
asserted (logical HIGH for `GPIO_ACTIVE_HIGH`) state **before** entering the
6.2–7.2 ms POR settling delay, so that the camera-board LDOs ramp up during
that delay.

#### Scenario: Power-on sequence with ENABLE GPIO

- **WHEN** `imx708_power_on()` is invoked and an ENABLE GPIO is present
- **THEN** the driver SHALL call `gpiod_set_value_cansleep(gpio, 1)` first
- **AND** then `usleep_range(6200, 7200)` for POR settling
- **AND** I2C transactions SHALL only be issued after that delay completes

#### Scenario: Power-off deasserts ENABLE GPIO

- **WHEN** `imx708_power_off()` is invoked and an ENABLE GPIO is present
- **THEN** the driver SHALL call `gpiod_set_value_cansleep(gpio, 0)` to cut
  power to the camera-board LDOs

### Requirement: Pico Mini DTS SHALL explicitly disable the ST7789V display node

The board file `rv1103g-luckfox-pico-mini.dts` SHALL contain an explicit
`status = "disabled"` override for the `fbtft@0` node, regardless of the
fact that its parent `&spi0` is already disabled. A heavy comment block MUST
explain that this is defense-in-depth and that RK_PC3 has been repurposed as
the IMX708 ENABLE GPIO.

#### Scenario: fbtft@0 is explicitly disabled

- **WHEN** the Pico Mini DTS is compiled
- **THEN** the resulting DTB SHALL show `fbtft@0` with `status = "disabled"`
  in the override applied at the board level
- **AND** the override SHALL be preceded by a comment block explaining the
  RK_PC3 repurposing and referencing the wiring documentation

### Requirement: Pico Mini DTS SHALL wire RK_PC3 as the IMX708 ENABLE GPIO

The board file `rv1103g-luckfox-pico-mini.dts` SHALL contain an `&imx708`
override declaring `enable-gpios = <&gpio1 RK_PC3 GPIO_ACTIVE_HIGH>`. A
heavy comment block MUST clarify that this drives the camera-board LDO
ENABLE (RPi FPC pin 17, CAM_GPIO0) — NOT a sensor reset — and that a custom
FPC adapter is required to break the stock pin-17-to-3V3 tie.

#### Scenario: enable-gpios is declared on imx708

- **WHEN** the Pico Mini DTS is compiled
- **THEN** the resulting DTB SHALL show `enable-gpios = <&gpio1 RK_PC3 1>` on
  the `imx708@1a` node (active-high polarity)
- **AND** the override SHALL be preceded by a comment block explaining the
  semantic (LDO ENABLE, not reset), the custom-adapter requirement, and the
  CRC-error investigation motivation

### Requirement: Driver and DTS SHALL carry heavy inline documentation

The driver and DTS SHALL contain inline comments explaining (a) the optional
ENABLE GPIO behavior, (b) the RC-POR fallback path, (c) the LDO-ENABLE-vs-
reset semantic distinction, and (d) the custom-adapter requirement. These
comments MUST appear in the driver header block, both `imx708_power_on()`
and `imx708_power_off()` callbacks, and the DT override block.

#### Scenario: Documentation is present in source

- **WHEN** a reader (human or AI agent) opens `imx708.c` or the Pico Mini DTS
- **THEN** the relevant comment blocks SHALL state that:
  - "MIPI/LVDS_RST" on the Luckfox silkscreen drives the camera-board LDO
    ENABLE input, not a sensor reset line
  - The IMX708 sensor's XCLR is generated internally by the camera-board RC
    POR circuit and is not exposed on the FPC
  - Stock Luckfox-to-RPi FPC adapters tie RPi pin 17 to 3V3 and will NOT gain
    power-control behavior from this change
  - The `enable-gpios` property is optional; absence falls back to RC-POR-only

### Requirement: A wiring documentation file SHALL be added

A new markdown documentation file SHALL be created (e.g.
`docs/imx708-enable-gpio-wiring.md`) describing the Luckfox-FPC ↔ RPi-FPC
adapter wiring, the CRC-error investigation motivation, the LDO-ENABLE-vs-
reset semantic note, and instructions for verifying the GPIO toggle from
user-space.

#### Scenario: Wiring documentation exists

- **WHEN** a reader opens the documentation file
- **THEN** it SHALL contain at minimum:
  - A pin-by-pin wiring table for the custom adapter
  - A statement that RPi pin 17 (CAM_GPIO0) is normally tied to 3V3 on stock
    adapters and MUST be broken out and routed to Luckfox MIPI/LVDS_RST
    (RK_PC3) for this change to have effect
  - A user-space verification recipe (e.g. using `gpioset` or sysfs) to
    confirm that asserting the GPIO powers the camera and deasserting it
    cuts power
