# Adapter Board Design Notes — Luckfox Pico (RV1103) ↔ RPi Camera Module v3

Reference notes for designing a KiCad adapter board between the Luckfox Pico
(RV1103) and the Raspberry Pi Camera Module v3 (Sony IMX708). Focus on signal
integrity, power, and bring-up debuggability.

---

## 1. Layer Stack — Decide This First

- **4-layer minimum** if budget allows: `SIG / GND / PWR / SIG`. Route MIPI on
  the top layer, referenced to a continuous ground plane directly underneath.
  This single decision does more for signal integrity than any trace tweak.
- **2-layer** is doable only if the MIPI run is very short (<30 mm) and there
  is a solid ground pour directly under the pairs with no breaks.
- Order **impedance-controlled** PCBs from the fab (JLCPCB, PCBWay, etc.).

---

## 2. MIPI CSI-2 — The Critical Signals

The IMX708 ribbon carries `CLK±` and 2 data pairs (RV1103 supports 2 lanes).
Treat these as the critical net class.

| Rule                         | Value                                      |
| ---------------------------- | ------------------------------------------ |
| Differential impedance       | **100 Ω ±10%**                             |
| Intra-pair skew (D+ vs D−)   | **< 5 mil (~0.13 mm)**                     |
| Inter-pair skew (CLK vs DAT) | **< 50 mil**                               |
| Spacing to other traces      | **3W** (3× the diff pair edge-to-edge gap) |
| Total length                 | Keep **< ~100 mm**                         |

### Routing rules

- Use the manufacturer's impedance calculator with their stack-up. Don't
  guess trace widths. For JLCPCB, see §10 (workflow) and §11 (captured
  values for this board).
- **Captured values for this board** (JLC, 4-layer 1.6 mm, 0.5 oz inner /
  1 oz outer, MIPI on L1 over L2 GND, 100 Ω diff non-coplanar). Read with
  the calculator's **Unit set to `mm`** on 2026-06-13. Pair spacing is the
  same for every stack-up: **0.2032 mm** (= 8 mil, the default — leave it).

  | Stack-up                       | Trace width  | Notes                                                                                   |
  | ------------------------------ | ------------ | --------------------------------------------------------------------------------------- |
  | `JLC04161H-7628 (Standard)`    | **0.2146 mm**| **Recommended / chosen.** JLC's default 1.59 mm stock — no "Special" surcharge, wider/robust traces, easy to hand-route. L1–L2 prepreg = 7628 RC49% (0.2028 mm). |
  | `JLC04161H-3313` (leftmost)    | 0.1148 mm    | Alt — JLC's lowest-cost / fastest tab; thinner 0.092 mm prepreg, narrower ~0.115 mm traces. |
  | `JLC04161H-3313A` (Special)    | —            | Avoid — "Special" stack-up, likely surcharge.                                           |
- **Reference plane must be unbroken** under every diff pair from connector
  to SoC. No splits, no slots, no via fields cutting the return path. *This
  is the #1 thing people get wrong.*
- **No vias mid-pair if avoidable.** If you must transition layers,
  transition both legs symmetrically and stitch a GND via within ~2 mm of
  the signal vias to give the return current a path.
- **No stubs.** Don't tee off, don't leave probe points on MIPI lines.
- **No 90° corners.** Use 45° or arcs.
- Use KiCad's **differential pair router** (`6` key during routing) — not
  two single traces routed near each other.
- Use **Tune Differential Pair Skew** to length-match.

---

## 3. Power

- IMX708 needs **2.8 V (analog), 1.8 V (IO), 1.05 V (core)**. The official
  RPi Cam v3 module has its own onboard regulators and just wants **3.3 V
  in** — confirm what your FPC pinout actually expects before sizing rails.
- **Decouple at the connector**: 10 µF bulk + 100 nF + 10 nF on each rail
  right next to the FPC pads.
- Keep analog and digital returns on the same plane but route digital noise
  sources away from the analog rail trace.

---

## 4. I²C, Clock, and Control GPIO

What this adapter actually needs (RPi Camera Module v3 specific):

- **I²C SCL/SDA — just route through, no pull-ups on the adapter.**
  The RPi Cam v3 has 2.2 kΩ pull-ups onboard. Adding more in parallel
  lowers the effective resistance and can cause edge-rate issues at
  400 kHz+. Verified: I²C works over loose dupont wires, which means
  pull-ups are present on the camera side.
- **XCLK / MCLK — not present on this adapter.** RPi Cam v3 has its own
  24 MHz oscillator on the module.
- **CAM_GPIO (ENABLE, FPC pin 17) — one 0 Ω or DNP series jumper.**
  The RPi cam v3 has a single ENABLE line (no separate RESET / PWDN).
  Leaving it as a 0 Ω resistor lets you lift it during bring-up if the
  polarity needs to flip.

### Voltage check (critical — adapter assumes 3.3 V signaling)

The RPi cam v3 expects **3.3 V** on I²C SCL/SDA and on CAM_GPIO. The
Luckfox RV1103 GPIO bank used for these signals must be configured for
3.3 V (not 1.8 V). If the chosen bank is 1.8 V-only, this adapter
needs a level shifter (e.g. TXS0102 for I²C + a single-channel shifter
for ENABLE) — otherwise the camera won't ACK on I²C.

> If you're not sure which bank the Luckfox pinout puts I²C/GPIO on,
> check the SoC reference manual for the bank's IO voltage selection
> before committing the BOM. It's much cheaper to add an unpopulated
> level-shifter footprint now than to spin a rev 2.

---

## 5. Mechanical / Footprint

- **22-pin 0.5 mm pitch FPC connector**, **bottom contact** to match the
  RPi v3 cable orientation. Get this wrong and you'll need a twisted cable.
- Verify **pin 1 orientation** on both the SoC side and the camera side.
  Draw the pinout on paper, then mirror-check against the Cam v3 / IMX708
  datasheet.
- **Anchor every pin number to the physical part before trusting it.** Pin
  numbers copied from a breakout's silkscreen, a wiki table, or your own
  bring-up notes are only valid in *that board's* counting direction, which
  may run opposite to the KiCad footprint's. Both artifacts can be perfectly
  self-consistent and still disagree — and neither DRC nor ERC can detect it,
  because each is right in its own frame. Before routing a connector, tie the
  numbering to something physical: the part's pin-1 mark plus one known
  signal (3V3, or the ground-pin pattern). *This exact mismatch mirrored J1 on
  rev 1 and destroyed a camera module by putting 3V3 on the camera's GND pin.*
- Add **mounting holes** + a copper pour pull-back so you can screw it
  down without shorting.

---

## 6. ESD / Robustness

- Add a **TVS array** on SDA/SCL and on GPIO lines going off-board.
- **Skip ESD protection on MIPI** unless you have a low-capacitance ESD
  part rated >1 GHz. The wrong part will ring the lines worse than ESD
  would.

---

## 7. Test Points

A test point is a small exposed pad of copper whose only job is to give a
multimeter probe or scope clip somewhere to land. Electrically connected to
a net you care about, but otherwise inert.

### Forms

1. **Bare pad** — circle of exposed copper, ~1–1.5 mm. Free. (Recommended
   for this board.)
2. **Through-hole loop / pin** — plated hole, solder wire or clip a hook
   probe. Keystone 5000-series.
3. **Header pin** — 0.1" pin, easy to clip onto, takes more space.

### Where to put them on this adapter

- Every power rail entering the camera connector (3.3 V, 1.8 V, etc.)
- **GND** — always, near every signal cluster (short scope ground = clean
  measurement)
- **I²C SCL** and **SDA**
- **CAM_GPIO (ENABLE)** — the single control line (see §4). The RPi Cam v3
  has no separate RESET / PWDN, so there's nothing else to probe here.

> No XCLK test point on this adapter: the Cam v3 has its own onboard
> 24 MHz oscillator, so no clock crosses the FPC (see §3, §4).

### Where NOT to put them

- **Not on MIPI CSI-2 pairs.** The stub will wreck the impedance, and you
  can't usefully scope >1 GHz differential signals with a typical probe.

### In KiCad

- Place footprint `TestPoint:TestPoint_Pad_1.5x1.5mm` or `_D1.5mm`.
- Connect the single pad to the net.
- **Silkscreen labels matter** — `TP1: 1V8`, `TP2: XCLK`, etc. At 2 AM
  you will not remember which pad is which.

---

## 8. KiCad-Specific Tips

- Define a **net class** `MIPI` with the impedance-targeted width/gap, then
  assign CSI pairs to it. Skew tuning won't work right otherwise.
- Run **DRC with "all errors"** before fab.
- Generate a **3D render** and physically check FPC connector orientation
  against a real cable before ordering.

---

## 10. JLCPCB Impedance Calculator — What It Actually Tells You

Source: <https://jlcpcb.com/help/article/user-guide-to-the-jlcpcb-impedance-calculator>

The calculator is the right tool to size your MIPI traces. Feed it:

- Layer count
- Total board thickness
- Copper weight (inner / outer)
- Target impedance (single-ended or differential)
- For diff pairs: conductor-to-conductor spacing
- For coplanar waveguide: conductor-to-ground gap

It returns the trace width(s) and the recommended stack-up.

### Supported impedance ranges

| Type           | Range          |
| -------------- | -------------- |
| Single-ended   | **20 – 90 Ω**  |
| Differential   | **50 – 150 Ω** |

100 Ω diff (MIPI CSI-2) and 90 Ω single-ended (USB) are both in range.

### Materials JLC uses

| Layers | Material                  | Notes                                 |
| ------ | ------------------------- | ------------------------------------- |
| 4 – 8  | **Nan Ya NP-155F**        | Standard FR-4 family                  |
| 10+    | **SYTECH S1000-2M**       | Higher layer-count boards             |

Core εr (Dk) ranges from **~3.99 to 4.56** depending on thickness — the
calculator picks the right value automatically once you choose a stack-up.
This is normal FR-4 territory; nothing exotic, nothing low-loss.

### Copper weights

| Layer    | 0.5 oz   | 1 oz    |
| -------- | -------- | ------- |
| External | —        | 1.6 mil |
| Internal | 0.6 mil  | 1.2 mil |

External copper is fixed at 1 oz / 1.6 mil. Inner layers can be either.

### What the article does **not** publish

These are **not** in the public guide — you discover them by running the
calculator yourself with your chosen stack-up:

- Specific named stack-up codes (e.g. "JLC04161H-XXXX")
- Trace width / gap numbers for any specific impedance
- Minimum trace width or spacing for impedance control
- Pricing
- Ordering instructions or how to mark gerbers as impedance-controlled

### Practical workflow for this board

1. Decide layer count and finished thickness (4-layer / 1.6 mm is the
   default and cheapest).
2. Choose copper: **1 oz outer, 0.5 oz inner** is fine for this board.
3. Open the JLC impedance calculator, plug in those numbers + 100 Ω diff
   + your chosen pair spacing, and read off the trace width.
4. Apply that trace width / gap to the `MIPI` net class in KiCad.
5. When ordering, select the impedance-control option and provide the
   target impedance(s) and the diff-pair net names. JLC will adjust trace
   widths slightly during fab to hit target — that's expected.

> **Don't trust generic "100 Ω = 7.5 mil / 5.5 mil" numbers from the
> internet.** They depend entirely on dielectric height, εr, and copper
> weight. Always pull your own numbers from the calculator with the exact
> stack-up you'll order.

---

## 11. JLCPCB Calculator — Exact Inputs to Use

URL: <https://jlcpcb.com/pcb-impedance-calculator>

Open the page, dismiss the cookie banner, then enter the values below.

### Step 1 — Top of page (set once, applies to all impedance rows)

| Field                  | Value     |
| ---------------------- | --------- |
| Layers                 | `4`       |
| PCB Thickness          | `1.6` mm  |
| Inner Copper Weight    | `0.5oz`   |
| Outer Copper Weight    | `1oz`     |
| Unit                   | `mm`      |

Layers / thickness / copper are the page defaults. **Switch Unit from the
default `mil` to `mm`** so the results match the values captured in §2.

### Step 2 — Impedance row 1 (MIPI CSI-2 differential pairs)

In the row below "Impedance Configure":

| Field                              | Value                                |
| ---------------------------------- | ------------------------------------ |
| Impedance (Ω)                      | `100`                                |
| Type                               | `Differential Pair (Non coplanar)`   |
| Signal Layer                       | `L1`                                 |
| Top Ref                            | `/` (none — L1 is the top)           |
| Bottom Ref                         | `L2`                                 |
| Trace Spacing (mm)                 | `0.2032` (= 8 mil default — leave it)|
| Impedance trace to copper (mil)    | leave blank / `/` (coplanar only)    |

> **Why "Non coplanar":** plain microstrip diff pair over a GND plane.
> "Coplanar" adds GND pour beside the traces on the same layer — fine if
> you're flooding GND between pairs anyway, but it's a different impedance
> calculation.

### Step 3 — No 50 Ω single-ended row needed for this board

The RPi Camera Module v3 has its own onboard 24 MHz oscillator, so no
MCLK / XCLK trace runs from the Luckfox across this adapter. The only
other single-ended signals on the 22-pin FPC are I²C (100–400 kHz) and
GPIOs (DC) — none need controlled impedance.

**Add a 50 Ω single-ended row only if your design adds:** USB, HDMI,
fast SPI (>~25 MHz), an SoC-provided MCLK, or any other ~100 MHz+
single-ended signal.

### Step 4 — Click **Calculate**

A row of blue tabs appears: `JLC04161H-3313`, `JLC04161H-3313A (Special)`,
`JLC04161H-7628 (Standard)`, etc. Click each tab to see its trace
dimensions.

### Step 5 — What to record per tab

For the tab(s) you care about, copy the rightmost columns of the row:

- **Trace Width (mil)**
- **Trace Spacing (mil)** — should be `8` unless you changed it
- **Impedance trace to copper** — `/` for non-coplanar (ignore)

#### Don't confuse three look-alike numbers

Several look-alike values appear near each other in the `JLC04161H-7628`
panel (in mm). Make sure you're reading the right one:

| Number        | What it is                                        | Where it appears                  |
| ------------- | ------------------------------------------------- | --------------------------------- |
| **0.2146 mm** | Trace width — the answer you want                 | Green cell, top row               |
| **0.2028 mm** | Actual prepreg thickness in this stack-up         | `Thickness (mm)` column, prepreg row |
| **`8.6 mil`** | Prepreg product's *nominal* thickness — stays in mil because it's just part of the material name | Material column (`7628, RC 49%, 8.6 mil`) |

Only the green top-row value is the trace width.

### Step 6 — Which tab to use

The page footnote says: *"The first stack-up calculated below is highly
recommended as it has lowest cost and quickest turn-around."*

- **First/leftmost tab** = cheapest → use this trace width
- **`JLC04161H-7628 (Standard)`** = JLC's default 1.59 mm 4-layer stock —
  what most orders actually ship as. If the first tab differs from 7628,
  consider matching 7628 to avoid the "Special" stack-up surcharge

### Sanity-check tip

Even though the page defaults *look* correct (4 / 1.6 / 0.5oz / 1oz /
mil), changing any of them and changing back can shift which stack-up
panels appear. If results feel off, hit refresh and re-enter once.

### Where to put the numbers

Once you have them, paste them into the relevant net-class entries in
KiCad and into §2 of this document (replacing the generic guidance with
the JLC-verified values).

---

## 12. Bring-Up Checklist (Rev 1)

Leave these on the board to make first power-on debuggable:

- [ ] **0 Ω jumpers** on CAM_GPIO (ENABLE) and I²C lines (so you can lift them)
- [ ] **Test points** on every power rail, SCL, SDA, and CAM_GPIO (ENABLE)
- [ ] **GND test points** near each signal cluster
- [ ] **Silkscreen labels** on every test point and connector
- [ ] **Pin-1 indicator** on the FPC connector silkscreen

> The RPi Cam v3 has a single ENABLE line (no separate RESET / PWDN) and an
> onboard 24 MHz oscillator (no XCLK). So there's no RESET/PWDN/XCLK jumper
> or test point to add — see §4.

When the IMX708 doesn't enumerate on first boot, the questions are:

1. "Is the rail actually at the right voltage?" → multimeter on power TPs
2. "Is ENABLE in the right state after boot?" → scope/meter on CAM_GPIO TP
3. "Is I²C transacting?" → scope on SCL/SDA TPs

> **Hardware note (verified on this setup):** the Luckfox line wired to
> CAM_GPIO idles at **1.8 V**, not 3.3 V, yet the IMX708 still powers on and
> captures frames. So an ENABLE level that reads "low-ish" against a 3.3 V
> expectation is not automatically the fault — confirm the rails and I²C
> before chasing the ENABLE voltage.

Get those answers before touching software.
