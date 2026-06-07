# Implementation Plan: IMX708 Software Power Control

**Branch**: `001-imx708-power-control` | **Date**: 2026-06-07 | **Spec**: [spec.md](./spec.md)

**Input**: Feature specification from `/specs/001-imx708-power-control/spec.md`

## Summary

Give the kernel software control over the IMX708 camera module's power on the
Luckfox Pico Mini, so the sensor can be deterministically powered off and back on
through the driver's existing power lifecycle — enabling the MIPI CSI-2 CRC-error
A/B power-sequencing investigation.

Technical approach: add an **optional** `enable-gpios` to the IMX708 sensor driver
(`devm_gpiod_get_optional`), asserted in `imx708_power_on()` before the
power-on-reset settle and deasserted in `imx708_power_off()`. The settle delay is
lengthened to ~25–30 ms unconditionally (clarified decision: this driver path is
specific to the RV1103/Pico Mini integration). The GPIO is declared **only** on
the Pico Mini board via a `&imx708` override in
`rv1103g-luckfox-pico-mini.dts` — never in the shared `.dtsi` — so all other board
variants and stock adapters keep working unchanged.

The controlled line is SoC **GPIO3_C5 (RK_PC5 / gpio117)** in the 1.8 V MIPI/CSI
domain; a custom adapter routes the camera module's LDO-enable (camera FPC pin 17)
to Luckfox FFC pin 16. HIGH (1.8 V) powers the module (I²C ACK at 0x1a, chip-ID
0x0708); LOW removes power (ENXIO).

## Technical Context

**Language/Version**: C (Linux kernel 5.10.160, kernel C dialect)

**Primary Dependencies**: Linux kernel media/i2c subsystem (`v4l2`), GPIO consumer
API (`<linux/gpio/consumer.h>`, `devm_gpiod_*`), runtime PM; Rockchip RV1103 DT.

**Storage**: N/A

**Testing**: On-device verification over serial console
(`sudo minicom -D /dev/ttyUSB1`, 115200 8N1, root). Tools on target: `i2c-tools`
(`i2cdetect`/`i2cget`), `dmesg`, sysfs `/sys/class/gpio`. `libgpiod` is NOT
installed. Host build via `./build.sh kernel` is necessary but NOT sufficient.

**Target Platform**: Luckfox Pico Mini (RV1103) embedded Linux; ARM
`arm-rockchip830-linux-uclibcgnueabihf`.

**Project Type**: Embedded firmware — single kernel sensor driver + board device
tree override. No application/test-suite layer.

**Performance Goals**: Reliable cold-start sensor enumeration on 100% of power-on
attempts; added power-on latency from the lengthened settle is ~20 ms and is
acceptable.

**Constraints**: Optional-by-default DT binding; board-scoped (Pico Mini only);
reversible to the known-good baseline; non-obvious hardware semantics documented
in-tree (inline + `docs/`).

**Scale/Scope**: One driver file (`imx708.c`) + one board DTS
(`rv1103g-luckfox-pico-mini.dts`) + one bring-up doc. ~30–50 LOC of change.

## Constitution Check

*GATE: Must pass before Phase 0 research. Re-check after Phase 1 design.*

Confirm the plan satisfies the constitution (`.specify/memory/constitution.md`, v1.1.0):

- [x] **I. On-Device Verification (NON-NEGOTIABLE)**: each behavioral change has a
      concrete on-device check over `sudo minicom -D /dev/ttyUSB1` with observable
      proof — `dmesg` probe line + chip-ID, `i2cdetect`/`i2cget` presence at 0x1a
      that toggles with power state. Defined in quickstart.md and the contract.
- [x] **II. Evidence-Based Hardware Facts**: GPIO3_C5 / RK_PC5 / gpio117 in the
      1.8 V MIPI/CSI domain is confirmed both on-device (2026-06-07: HIGH→ACK at
      0x1a / chip-ID 0x0708; LOW→ENXIO) AND by schematic-level corroboration —
      sibling sensor nodes (sc3336/sc4336/sc530ai) in the shared dtsi already use
      `<&gpio3 RK_PC5 GPIO_ACTIVE_HIGH>` as their camera power-control line.
- [x] **III. Backward Compatibility**: `enable-gpios` is optional
      (`devm_gpiod_get_optional`) and declared ONLY in the Pico Mini board DTS via
      a `&imx708` override — NOT in the shared `rv1103-luckfox-pico-ipc.dtsi`.
      Boards without the property retain prior power behavior. (See Complexity
      Tracking for the one accepted deviation: unconditional settle.)
- [x] **IV. Minimal, Reversible, Board-Scoped**: smallest change (one driver, one
      board DTS, one doc); documented revert path; baseline already verified clean
      of the superseded RK_PC3/fbtft change.
- [x] **V. Document the Non-Obvious In-Tree**: the LDO-enable-vs-reset semantics,
      1.8 V domain sufficiency, custom-adapter wiring, and "custom adapter only"
      precondition captured inline at the point of use and in
      `docs/imx708-enable-gpio-wiring.md`; the stale "no power supply control"
      header comment is corrected.

## Project Structure

### Documentation (this feature)

```text
specs/001-imx708-power-control/
├── plan.md              # This file
├── research.md          # Phase 0 output
├── data-model.md        # Phase 1 output (entities: enable line, sensor, board cfg)
├── quickstart.md        # Phase 1 output (build/flash/verify recipe)
├── contracts/
│   └── dt-binding.md    # DT property contract + observable behavior contract
└── tasks.md             # Phase 2 output (/speckit-tasks — not created here)
```

### Source Code (repository root)

```text
sysdrv/source/kernel/
├── drivers/media/i2c/imx708.c                          # driver: gpiod field,
│                                                        #   power_on/off, settle,
│                                                        #   probe acquire, comments
└── arch/arm/boot/dts/
    ├── rv1103-luckfox-pico-ipc.dtsi                     # SHARED — NOT modified
    └── rv1103g-luckfox-pico-mini.dts                    # board override: &imx708
                                                         #   { enable-gpios = ... }

docs/
└── imx708-enable-gpio-wiring.md                         # bring-up note (Principle V)
```

**Structure Decision**: Embedded firmware change, no app/test scaffolding. Two
source files plus one doc. The DT binding is added strictly as a **board-level
override** in the Pico Mini `.dts` to satisfy Constitution III; the shared
`.dtsi` (consumed by other IPC variants) is left untouched.

## Complexity Tracking

> Constitution Check passes. One conscious deviation is recorded per the
> clarification session.

| Item | Why Needed | Simpler Alternative Rejected Because |
|------|-----------|--------------------------------------|
| Lengthened ~25–30 ms settle applies **unconditionally** (not gated on `enable-gpios` presence) | Clarified decision (Session 2026-06-07): the `imx708.c` power path is specific to the RV1103/Pico Mini bring-up; a single code path is simpler and the cold-start reliability fix is desirable wherever this driver runs. | Gating the settle on `enable-gpios` presence adds a conditional branch for a ~20 ms latency saving on a path that, in practice, only this integration uses; the user judged the unconditional path cleaner. Not a functional regression — it only lengthens a settle delay. |
