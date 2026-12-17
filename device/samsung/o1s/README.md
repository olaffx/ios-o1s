# o1s: iOS 16 (XNU) on the Samsung Galaxy S21 5G (Exynos 2100)

A device port of [ios-sweet](../..) from the Redmi Note 10 Pro (Qualcomm SM7150)
to the Samsung Galaxy S21 5G `SM-G991B` (`o1s`, Exynos 2100 / S5E9840).

This is a native operating-system port: Apple's XNU kernel plus the unmodified
iPhone X iOS 16.7.16 userland, not an Android ROM or emulator.

## Verified device facts (SM-G991B, <serial redacted>)

Read from the actual phone in recovery (root adb), 2026-12-17. Full details and
sources in [docs/PORTING-ANALYSIS.md](docs/PORTING-ANALYSIS.md).

| Item | Value |
| --- | --- |
| SoC | Exynos 2100 (S5E9840), ARMv8.2-A, 8 GB LPDDR5 |
| CPU | 4x Cortex-A55 (MPIDR 0x000-0x300), 3x Cortex-A78 (0x400-0x600), 1x Cortex-X1 (0x700) |
| GIC | GICv3, GICD `0x10200000`, GICR `0x10240000` |
| Timer | 26 MHz; virtual timer PPI 11 = INTID 27 |
| PSCI | 1.0 via **`hvc`** (Exynos EL2 firmware), not `smc` |
| UFS | Samsung Exynos UFS host `0x13100000`, 4 KiB logical sectors, 119 GiB |
| PMIC | S2MPS23 via ACPM (`acpm_mfd_bus@15960000`) |
| Touch | Samsung LSI S6SY792 (`slsi_ts`, fw `y792_o1.bin`), i2c `0x48` on `hsi2c@105D0000` |
| Display | Exynos DECON `0x19F00000`, DSIM `0x19EC0000`, bootloader fb `0xfa000000`, 1080x2400 |
| Bootloader | Samsung S-Boot (G991BXXSJHZC2), unlocked; no `fastboot boot`; boot.img v3, recovery v2 |

## Layout

| Path | What |
| --- | --- |
| `shim/` | o1s boot shim (adapted from ios-sweet's `shim/`) packed as an Android boot image |
| `tools/adt.py` | Apple Device Tree serializer (for the future o1s ADT generator) |
| `docs/PORTING-ANALYSIS.md` | Phase 1+2 report: upstream architecture, Qualcomm dependencies, o1s hardware, port plan |
| `NOTES.md` | Engineering log of this port |

## Status

- [x] Phase 1: upstream source analysis
- [x] Phase 2: o1s device research (live DT, memory map, partitions, boot images)
- [x] Phase 3: isolated `device/samsung/o1s/` implementation
- [x] Phase 4: boot shim adapted and building (`shim/out/shim-boot-v3.img`)
- [x] Phase 4 test on hardware: shim flashed to BOOT -> stuck on the Samsung
      logo (no visible output, no reset). Next shim has persistent progress
      markers in the BOOT partition tail + watchdog reset fallback.
- [x] Phase 5 started: O1S machine config, platform match, PSCI `hvc`
      (patches 9001-9003, validated with git apply on xnu-8796)
- [ ] Phase 5: XNU adaptation (UFS, display, PMIC/touch drivers)
- [ ] Phase 6: iOS userland
- [ ] Phase 7: graphics and input
- [ ] Phase 8: validation

Nothing has been flashed to the phone yet. The recovery (TWRP) is left intact as
the rescue path; the stock boot image is backed up outside the repository.
