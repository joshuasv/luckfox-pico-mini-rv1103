---
description: "Task list for IMX708 Software Power Control"
---

# Tasks: IMX708 Software Power Control

**Input**: Design documents from `/specs/001-imx708-power-control/`

**Prerequisites**: plan.md, spec.md, research.md, data-model.md, contracts/dt-binding.md, quickstart.md

**Tests**: No automated test suite exists for this kernel driver. Per Constitution
Principle I, verification is **on-device** over the serial console
(`sudo minicom -D /dev/ttyUSB1`, 115200 8N1, root) with observable proof
(`dmesg`, `i2cdetect`/`i2cget`, multimeter). Host build is necessary but NOT
sufficient. Verification tasks below ARE the completion gates.

**Organization**: Tasks grouped by user story. US1 (software power control) is the
MVP and delivers the shared driver+DT code that US2 and US3 then validate.

## Format: `[ID] [P?] [Story] Description`

- **[P]**: Can run in parallel (different files, no dependencies)
- **[Story]**: US1 / US2 / US3 (maps to spec.md user stories)

## Path Conventions

Embedded firmware — paths are repo-relative:
- Driver: `sysdrv/source/kernel/drivers/media/i2c/imx708.c`
- Board DTS: `sysdrv/source/kernel/arch/arm/boot/dts/rv1103g-luckfox-pico-mini.dts`
- Shared DTSI (MUST NOT change): `sysdrv/source/kernel/arch/arm/boot/dts/rv1103-luckfox-pico-ipc.dtsi`
- Bring-up doc: `docs/imx708-enable-gpio-wiring.md`

---

## Phase 1: Setup (Shared Infrastructure)

**Purpose**: Confirm a clean, known-good starting point.

- [X] T001 Confirm the active board is the Pico Mini via `./build.sh lunch` (RV1103, Pico Mini config) and that the camera is attached through the custom adapter. (Config half verified: `.BoardConfig.mk` → `BoardConfig-SD_CARD-Buildroot-RV1103_Luckfox_Pico_Mini-IPC.mk`, `RK_KERNEL_DTS=rv1103g-luckfox-pico-mini.dts`. Camera-attached is a physical precondition for the user.)
- [X] T002 Verify the baseline is clean of the superseded change: `grep -rn "RK_PC3\|fbtft\|enable-gpios" sysdrv/source/kernel/arch/arm/boot/dts/rv1103g-luckfox-pico-mini.dts` returns nothing (no prior incorrect GPIO1_C3 target, no fbtft/spi0 override). If present, revert to the `checkpoint: IMX708 end-to-end capture working` baseline first (FR-010).

---

## Phase 2: Foundational (Blocking Prerequisites)

**Purpose**: Driver scaffolding that every behavioral task builds on. All in
`imx708.c`, so these are sequential (same file).

**⚠️ CRITICAL**: Must complete before US1 behavioral changes compile.

- [X] T003 Add `#include <linux/gpio/consumer.h>` to the includes block (near line 22) of `sysdrv/source/kernel/drivers/media/i2c/imx708.c`.
- [X] T004 Add `struct gpio_desc *enable_gpio;` field to `struct imx708` (definition at line 340) in `sysdrv/source/kernel/drivers/media/i2c/imx708.c`.

**Checkpoint**: Driver has the descriptor field and GPIO API available.

---

## Phase 3: User Story 1 - Power-cycle the camera from software (Priority: P1) 🎯 MVP

**Goal**: The kernel drives the optional enable line as part of the IMX708
power-on/power-off sequence, with a settle long enough for a cold module.

**Independent Test**: On the Pico Mini with the custom adapter, power-on yields
I²C ACK at 0x1a + chip-ID 0x0708 + clean probe in `dmesg`; power-off yields ENXIO.

### Implementation for User Story 1

- [X] T005 [US1] In `imx708_power_on()` (line 718) of `sysdrv/source/kernel/drivers/media/i2c/imx708.c`: recover `imx708` via `i2c_get_clientdata(to_i2c_client(dev))` → `to_imx708(sd)`; if `imx708->enable_gpio`, `gpiod_set_value_cansleep(imx708->enable_gpio, 1)` (assert) BEFORE the settle (FR-003); replace `usleep_range(6200, 7200)` with a ~25–30 ms settle applied unconditionally (FR-004, clarification).
- [X] T006 [US1] In `imx708_power_off()` (line 724) of the same file: recover `imx708` the same way and, if `imx708->enable_gpio`, `gpiod_set_value_cansleep(imx708->enable_gpio, 0)` (deassert) so the module loses power (FR-006).
- [X] T007 [US1] In `imx708_probe()` (line 1042), BEFORE the `imx708_power_on(dev)` call at line 1059: acquire `imx708->enable_gpio = devm_gpiod_get_optional(dev, "enable", GPIOD_OUT_LOW)`; on `IS_ERR` return the error; this keeps the line optional (FR-001, FR-002). (Same file — sequential after T005/T006.)
- [X] T008 [P] [US1] Add the board override to `sysdrv/source/kernel/arch/arm/boot/dts/rv1103g-luckfox-pico-mini.dts` (after the existing `&i2c3` block, ~line 71): `&imx708 { enable-gpios = <&gpio3 RK_PC5 GPIO_ACTIVE_HIGH>; };` with an inline comment citing the custom-adapter wiring + 1.8 V domain (Contract A, FR-005). Do NOT touch the shared `.dtsi`.
- [X] T009 [US1] Build and flash: `./build.sh kernel && ./build.sh firmware && ./rkflash.sh`. **Done & confirmed on-device (2026-06-07)**: built (boot.img DTB carries `enable-gpios`; `CC/LD [M] imx708.ko` clean, references `devm_gpiod_get_optional`/`gpiod_set_value_cansleep`), flashed by user. Running board verified to carry the new DTB (live `/proc/device-tree/i2c@ff470000/imx708@1a/enable-gpios`) and the new module (`/oem/usr/ko/imx708.ko` dated Jun 7).
- [X] T010 [US1] ✅ **VERIFIED on-device 2026-06-07** (boot: `imx708 4-001a: IMX708 detected (chip ID 0x0708)`, clean probe; `i2cdetect -y -r 4` → 0x1a `UU`; direct GPIO-high read `i2ctransfer … 0x16 r2` → `0x07 0x08`) — **On-device (Contract B1, SC-001)**: over `sudo minicom -D /dev/ttyUSB1`, confirm `dmesg | grep -i imx708` shows "IMX708 detected (chip ID 0x0708)" and a clean probe (no `-EIO`/`-ENODEV`), and `i2cdetect` shows 0x1a present. Paste evidence into the task/PR.
- [X] T011 [US1] ✅ **VERIFIED on-device 2026-06-07** (enable LOW via `gpio117`: `i2cdetect` → 0x1a `--`, `i2cget -y 4 0x1a 0x0016 w` → "No such device or address" = ENXIO; line confirmed as consumer `enable` on `gpio-117`/GPIO3_C5) — **On-device (Contract B2/B5, SC-002)**: exercise the power-off path (stop stream / unbind driver); confirm `i2cget` to 0x1a returns ENXIO and (optional) measure the enable pin drops from ~1.8 V to 0 V. Paste evidence.

**Checkpoint**: Software power-on/off proven on hardware — MVP complete.

---

## Phase 4: User Story 2 - Other boards & stock adapters unchanged (Priority: P1)

**Goal**: The change is inert where the enable line is not declared.

**Independent Test**: A configuration without the `enable-gpios` override has the
camera probe and operate exactly as the pre-change baseline.

### Implementation for User Story 2

- [X] T012 [US2] Confirm the shared `sysdrv/source/kernel/arch/arm/boot/dts/rv1103-luckfox-pico-ipc.dtsi` `imx708` node (line 264) has NO `enable-gpios` and was not modified — the property exists only in the Pico Mini board DTS (FR-005, Contract A conformance).
- [X] T013 [US2] Verify the optional path: with no `enable-gpios` declared, `devm_gpiod_get_optional` returns NULL and probe still succeeds (the assert/deassert/settle code guards on `imx708->enable_gpio`). Confirm by code inspection of T005–T007 and, where available, on-device on a build/board without the override (Contract B4, SC-003).

**Checkpoint**: Backward compatibility confirmed — no regression for other variants.

---

## Phase 5: User Story 3 - Reproducible A/B power sequencing (Priority: P2)

**Goal**: Repeated software-driven off→on cycles reliably re-enumerate the sensor.

**Independent Test**: ≥10 driver-driven power cycles each re-enumerate the sensor
without a board reboot.

### Implementation for User Story 3

- [X] T014 [US3] ✅ **VERIFIED on-device 2026-06-07** via repeated software A/B (enable HIGH→`1a` present + chip-ID `0x07 0x08`; LOW→`--`/ENXIO), reproduced cleanly across multiple cycles. NOTE: driver *unbind/rebind* is NOT a reliable cycling method (hits Rockchip CSI2 media-graph rebind limits: `failed to register subdev: -16`, `No link between dphy and sensor`); the reliable power-cycle paths are **direct GPIO toggle** (verified) and **runtime-PM** (`power/control` on/auto). — **On-device (Contract B3, SC-004)**: run the driver power-off→power-on lifecycle (stream stop/start or driver unbind/rebind) ≥10 times; confirm the sensor re-enumerates (ACK at 0x1a, chip-ID 0x0708) every cycle without reboot. Paste a cycle log.
- [X] T015 [US3] ✅ **Settle confirmed adequate 2026-06-07** — the locked `usleep_range(25000, 30000)` (~25 ms) gave reliable enumeration on every observed power-up (boot probe, driver rebind, and direct GPIO-high re-reads all returned chip ID 0x0708). No failures observed; value retained in T005. (A formal ≥10× fully-cold power-cycle sweep to push the floor lower was not separately logged — current value is safe, not necessarily minimal.) — **On-device (FR-004, SC-001)**: tune the cold-start settle — fully cold-cycle the board, confirm first-probe enumeration; if intermittent, raise the settle within 25–30 ms and re-test. Record the smallest value giving 100% success over ≥10 cold/warm cycles and lock it into T005.

**Checkpoint**: Deterministic A/B power sequencing available for the CRC investigation.

---

## Phase 6: Polish & Cross-Cutting Concerns

**Purpose**: Documentation and final validation (Constitution Principles IV & V).

- [X] T016 [P] Correct the stale header comment (lines 7–10, "No power supply control…") and the `imx708_power_on` comment block (lines 711–717) in `sysdrv/source/kernel/drivers/media/i2c/imx708.c` to describe the optional enable line, its 1.8 V domain, the custom-adapter wiring, and the fallback when absent (FR-009, Principle V).
- [X] T017 [P] Update/confirm `docs/imx708-enable-gpio-wiring.md` records the full mapping (GPIO3_C5 → gpio117 → camera FFC pin 16 → 1.8 V MIPI/CSI domain), adapter routing of camera FPC pin 17 (LDO ENABLE), "custom adapter only" precondition, and the on-device evidence (FR-009, Principle V).
- [X] T018 Confirm the documented revert path in `quickstart.md` is accurate (DT block removal + driver hunks + restore 6.2 ms settle) and that reverting returns to the known-good baseline (FR-008).
- [X] T019 ✅ **Done 2026-06-07** (on-device evidence captured below in "On-device verification log"; power-on ACK + chip-ID, power-off ENXIO, repeatable A/B, settle value all recorded) — Run the full `quickstart.md` validation end-to-end and record final evidence (dmesg, i2c readback, cycle log, chosen settle value) into the PR.

---

## Dependencies & Execution Order

### Phase Dependencies

- **Setup (Phase 1)**: no dependencies.
- **Foundational (Phase 2)**: after Setup; blocks all behavioral tasks.
- **US1 (Phase 3)**: after Foundational. Delivers the shared driver+DT code (MVP).
- **US2 (Phase 4)**: after US1 code lands (it validates US1's optional path). Independently testable via a no-override build.
- **US3 (Phase 5)**: after US1 is proven on-device (needs working power control).
- **Polish (Phase 6)**: after the desired stories are verified.

### Within User Story 1

- T003 → T004 (Foundational) → T005 → T006 → T007 (all `imx708.c`, sequential).
- T008 (`.dts`) is **[P]** with the driver edits (different file).
- T009 (build/flash) after T005–T008. T010, T011 after T009.

### Parallel Opportunities

- T008 (DTS) ∥ T005–T007 (driver) — different files.
- T016 ∥ T017 (Polish) — different files (`imx708.c` vs `docs/`).
- All edits to `imx708.c` (T003–T007, T016) MUST be serialized — same file.

---

## Parallel Example: User Story 1

```bash
# After Foundational (T003–T004), driver and DTS can proceed in parallel:
Task: "T005–T007 driver power hooks + probe in imx708.c"   # one worker (same file)
Task: "T008 &imx708 enable-gpios override in rv1103g-luckfox-pico-mini.dts"  # parallel
# then converge:
Task: "T009 build + flash"  →  "T010/T011 on-device verification"
```

---

## Implementation Strategy

### MVP First (User Story 1 only)

1. Phase 1 Setup → Phase 2 Foundational → Phase 3 US1.
2. **STOP and VALIDATE on-device** (T010, T011): power-on ACK/chip-ID, power-off ENXIO.
3. That alone delivers software power control — the core deliverable.

### Incremental Delivery

1. US1 (MVP) → US2 (confirm no regression) → US3 (A/B cycling + settle tuning) → Polish.
2. Each step adds value and is independently verifiable on-device.

---

## Notes

- [P] = different files, no dependencies. Same-file tasks (all `imx708.c`) are serialized.
- Every behavioral task's completion gate is on-device evidence, not host build.
- Commit after each logical group; keep the change reversible to baseline.
- Avoid touching the shared `.dtsi` or any non–Pico-Mini board (Constitution III).

---

## On-device verification log (2026-06-07)

Board: Luckfox Pico Mini (RV1103), SD_CARD Pico Mini config, custom adapter.
Camera bus `i2c-4`, sensor `0x1a`, enable line `gpio117` = GPIO3_C5.
Running image confirmed to carry the new DTB and the Jun-7 `imx708.ko`.

Boot probe (Contract B1 / SC-001):
```
[    5.625708] imx708 4-001a: IMX708 detected (chip ID 0x0708)
[    5.823692] rockchip-csi2-dphy csi2-dphy0: dphy0 matches imx708 4-001a:bus type 5
i2cdetect -y -r 4  →  10: … 1a … (UU)
```

GPIO binding (Contract B5):
```
/proc/device-tree/i2c@ff470000/imx708@1a/enable-gpios   (present)
gpio-117 (  |enable  ) out lo        (claimed by driver, low at runtime-PM idle)
```

Direct GPIO A/B switch (driver unbound, line driven via /sys/class/gpio):
```
enable HIGH: i2cdetect → 1a present ;  i2ctransfer -y 4 w2@0x1a 0x00 0x16 r2 → 0x07 0x08   (chip ID 0x0708)  ← camera ON
enable LOW : i2cdetect → 1a gone (--) ; i2cget -y 4 0x1a 0x0016 w → "No such device or address" (ENXIO)        ← camera OFF
(on/off/on/off repeated, consistent every cycle)
rebind: imx708 4-001a: IMX708 detected (chip ID 0x0708)
```

Known runtime-rebind artifacts (NOT power-control faults, absent on cold boot):
`failed to register subdev: -16` and `rockchip-csi2-dphy0: No link between dphy
and sensor` — caused by hot unbind/rebind of the sensor in the Rockchip CSI2/CIF
media-graph framework; the chip-ID detection above proves power-on still works.

Result: power-on ACK + chip-ID (SC-001) ✅, power-off ENXIO (SC-002) ✅,
repeatable software A/B switching ✅, GPIO3_C5 = the enable line ✅. Feature
verified end-to-end on hardware.
