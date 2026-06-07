# Contract: `enable-gpios` DT binding + observable power behavior

The interfaces this feature exposes are (1) a device-tree property and (2) the
observable on-device behavior tied to it. Both are contracts the implementation
must satisfy and the on-device verification must prove.

## Contract A — Device-tree binding

**Property**: `enable-gpios` on the `imx708` sensor node.

| Field | Contract |
|-------|----------|
| Name | `enable-gpios` |
| Type | single GPIO specifier |
| Value (Pico Mini) | `<&gpio3 RK_PC5 GPIO_ACTIVE_HIGH>` |
| Semantics | active level (HIGH) = module powered; inactive (LOW) = unpowered |
| Optionality | OPTIONAL — driver uses `devm_gpiod_get_optional(dev, "enable", GPIOD_OUT_LOW)` |
| Location | board override only: `rv1103g-luckfox-pico-mini.dts` (`&imx708 { … };`) |
| Forbidden location | shared `rv1103-luckfox-pico-ipc.dtsi` (would leak to other boards) |

Expected board override (Pico Mini):

```dts
&imx708 {
    /* Custom adapter routes camera FPC pin 17 (LDO ENABLE) to FFC pin 16 =
     * GPIO3_C5 (1.8 V MIPI/CSI domain). HIGH powers the module. Pico Mini only. */
    enable-gpios = <&gpio3 RK_PC5 GPIO_ACTIVE_HIGH>;
};
```

**Conformance**:
- DTB compiles; the `imx708` node carries `enable-gpios` only on the Pico Mini.
- A build of any other variant shows the `imx708` node WITHOUT `enable-gpios`.

## Contract B — Observable power behavior (on-device)

| # | Stimulus | Expected observable | Spec ref |
|---|----------|---------------------|----------|
| B1 | Driver powers sensor ON (assert + ~25–30 ms settle) | `dmesg`: "IMX708 detected (chip ID 0x0708)", probe success, no `-EIO`/`-ENODEV`; `i2cdetect`/`i2cget` ACK at 0x1a | FR-001,003,004,007; SC-001 |
| B2 | Driver powers sensor OFF (deassert) | I²C access to 0x1a fails with ENXIO; sensor absent from `i2cdetect` | FR-006; SC-002 |
| B3 | Full OFF→ON cycle (no reboot) | sensor re-enumerates and is usable again | US3; SC-004 |
| B4 | Property ABSENT (other board / stock adapter) | camera probes and operates as pre-change baseline (only the settle is marginally longer) | FR-002; SC-003 |
| B5 | Enable line measured | active state ≈ 1.8 V at the pin; toggles with driver power state | FR; Decision 1 |

**Conformance method**: serial console `sudo minicom -D /dev/ttyUSB1`
(115200 8N1, root). Evidence (dmesg line / i2c readback / multimeter reading)
pasted into the task/PR record per Constitution Principle I. Host build alone
does NOT satisfy any row.

## Non-goals (explicit)

- No sysfs/debugfs control surface is added (FR-011).
- No change to MIPI lane config, register tables, or streaming logic.
- No change to the shared `.dtsi` or to any non–Pico-Mini board.
