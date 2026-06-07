<!--
SYNC IMPACT REPORT
==================
Version change: 1.0.0 → 1.1.0
Bump rationale (1.1.0): MINOR — Principle V materially expanded to make new-camera
  onboarding a first-class documentation target (required integration facts a new
  agent must record). No principle removed or redefined.
Prior (1.0.0): Initial ratification — first concrete constitution replacing the
  unfilled template (MAJOR baseline).

Principles defined:
  I.   On-Device Verification (NON-NEGOTIABLE)
  II.  Evidence-Based Hardware Facts
  III. Backward Compatibility Across Board Variants
  IV.  Minimal, Reversible, Board-Scoped Changes
  V.   Document the Non-Obvious In-Tree

Added sections:
  - Hardware Verification Standards (constraints)
  - Development Workflow & Quality Gates
  - Governance

Templates requiring updates:
  ✅ .specify/templates/plan-template.md — Constitution Check aligned to on-device gate
  ✅ .specify/templates/spec-template.md — compatible as-is (no mandatory section change)
  ✅ .specify/templates/tasks-template.md — compatible; on-device verification task class noted
  ⚠ .specify/templates/commands/*.md — directory not present in this install; no action

Deferred TODOs: none.
-->

# Luckfox Pico Firmware SDK Constitution

This constitution governs changes to the Luckfox Pico embedded Linux SDK
(RV1103/RV1106 firmware: U-Boot, kernel, device trees, drivers, rootfs, media,
and reference apps). It is binding on all specs, plans, tasks, and
implementations produced through the Spec Kit workflow.

## Core Principles

### I. On-Device Verification (NON-NEGOTIABLE)

Every change MUST be validated on real target hardware before it is considered
complete. The authoritative test channel is the board's serial console:
`sudo minicom -D /dev/ttyUSB1` (115200 8N1; root login). **If a change does not
demonstrably work on-device, the change is useless and MUST NOT be marked done.**

- Host-only compilation, static reasoning, simulation, or "the code looks
  correct" are NEVER sufficient evidence of completion.
- Verification MUST produce observable proof: a `dmesg` line, an `i2c`/sysfs
  readback, a measured signal, a captured frame, or equivalent — pasted into the
  task/PR record.
- A feature's acceptance criteria are not satisfied until the on-device check
  passes. A failing or unrun on-device check blocks "done".

Rationale: this is embedded firmware against physical silicon and analog
hardware; the only ground truth is the running board. Assumptions that survive a
clean host build routinely fail on the device.

### II. Evidence-Based Hardware Facts

Pin assignments, GPIO numbers, I/O-voltage domains, net routing, and connector
pinouts MUST be confirmed against the board schematic AND observed on-device
before they enter a spec, plan, or implementation.

- A silkscreen label or net name (e.g. a pin marked "RST") is NOT proof of its
  function, its SoC ball, or what it is electrically connected to.
- Every hardware claim recorded in an artifact MUST cite its evidence: schematic
  location and/or the on-device measurement that confirmed it.

Rationale: a single unverified pin assumption can invalidate an entire change;
hardware facts are cheap to verify and expensive to get wrong.

### III. Backward Compatibility Across Board Variants

A change MUST NOT break other Luckfox board variants or existing hardware setups.

- New device-tree bindings MUST be optional-by-default: drivers fall back to
  prior behavior when the property is absent.
- Board-specific behavior lives in board-level DTS overrides, NOT in shared
  `.dtsi` files consumed by multiple boards.
- Changes are scoped to the board(s) actually verified; other variants retain
  their existing behavior unless explicitly in scope and re-verified.

Rationale: the SDK targets 12+ hardware variants from shared sources; an
unscoped change silently regresses boards no one tested.

### IV. Minimal, Reversible, Board-Scoped Changes

Prefer the smallest change that satisfies the requirement.

- Each change MUST have a documented revert path (which files/hunks to drop and
  how to rebuild/reflash).
- Unrelated edits, opportunistic refactors, and speculative generality are out
  of scope unless the spec requires them.
- Wrong or superseded changes MUST be reverted to the known-good baseline rather
  than patched in place.

Rationale: small reversible diffs are diagnosable on hardware; large speculative
ones hide which hunk broke the board.

### V. Document the Non-Obvious In-Tree (Camera Onboarding First-Class)

Hardware semantics a future reader cannot derive from the code MUST be captured
in-tree: inline comments at the point of use plus a `docs/` artifact where
warranted, cross-referenced.

- Required topics include: signal semantics that differ from their label
  (e.g. LDO-enable vs. sensor-reset), I/O-voltage domains, custom-adapter
  wiring, and any "this only works if…" preconditions.
- Comments MUST state the evidence and the fallback behavior, not just the what.
- **Camera bring-up is a first-class documentation target.** When adding or
  bringing up a new camera sensor, the non-obvious integration knowledge MUST be
  recorded — inline and in a `docs/` bring-up note — so that a NEW agent can
  onboard the next camera by following documented precedent instead of repeating
  the investigation. At minimum capture: I²C bus and address; clock source (host
  `xvclk` vs. on-module oscillator); reset/enable/power line mapping (SoC ball →
  sysfs GPIO → connector pin → I/O-voltage domain); MIPI lane configuration;
  adapter/FPC wiring; and the provenance of any sensor register tables.

Rationale: the next maintainer (human or AI) must not have to re-derive
hard-won, schematic-and-scope-level hardware facts. Adding a new camera should be
a documented, repeatable procedure — not a fresh from-scratch reverse-engineering
effort each time.

## Hardware Verification Standards

- **Console**: `sudo minicom -D /dev/ttyUSB1`, 115200 8N1, root login. The
  adapter may re-enumerate; confirm the live `/dev/ttyUSB*` before each session.
- **On-target tooling**: `i2c-tools` (`i2cdetect`, `i2cget`, `i2ctransfer`) are
  available. `libgpiod` is NOT installed — drive GPIOs via sysfs
  (`/sys/class/gpio`). Rockchip GPIO numbering: `gpioN` chip base from
  `/sys/class/gpio/gpiochip*`; line = bank(A=0,B=1,C=2,D=3)*8 + pin.
- **What "verified" means** by change type:
  - Driver/DT probe change → `dmesg` shows successful probe (no `-EIO`/`-ENODEV`),
    plus the intended new behavior observed.
  - GPIO/power change → measured signal and/or `i2c` presence toggling with state.
  - Capture/media change → a real frame or stream captured on-device.
- **Build/flash path**: `./build.sh kernel` (+ `./build.sh firmware`), flash,
  then verify over the console. A clean build is necessary but NOT sufficient.

## Development Workflow & Quality Gates

1. Spec Kit flow: `/speckit-specify` → `/speckit-plan` → `/speckit-tasks` →
   `/speckit-implement`. Hardware facts enter the spec only once Principle II is
   satisfied.
2. The plan's Constitution Check MUST confirm: optional-by-default bindings
   (III), board-scoped + reversible design (IV), and a concrete on-device
   verification method (I).
3. Each task that changes device behavior MUST carry an explicit on-device
   verification step; that step is the task's completion gate.
4. A feature is "done" only when its acceptance criteria are proven on-device per
   Principle I, with evidence recorded.

## Governance

This constitution supersedes ad-hoc practice for changes in this SDK. The
on-device verification gate (Principle I) is the final authority on completion —
no review approval, passing host build, or design elegance overrides a failing or
absent on-device check.

- **Amendments** MUST be made by editing this file with a Sync Impact Report and
  a version bump, and propagating to dependent Spec Kit templates.
- **Versioning** (semantic): MAJOR = principle removal/redefinition or
  incompatible governance change; MINOR = new principle/section or materially
  expanded guidance; PATCH = clarifications and non-semantic refinements.
- **Compliance** is checked at the plan and implement gates; violations MUST be
  resolved or explicitly justified in the plan's Complexity/Deviation notes
  before implementation proceeds.

**Version**: 1.1.0 | **Ratified**: 2026-06-07 | **Last Amended**: 2026-06-07
