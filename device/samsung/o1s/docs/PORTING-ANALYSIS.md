# Porting analysis: ios-sweet (Qualcomm SM7150) -> Samsung Galaxy S21 (Exynos 2100, o1s)

Date: 2026-12-17. Phase 1 (source analysis) and Phase 2 (device research) of the port.
Every o1s fact below was read from the actual device (SM-G991B, <serial redacted>)
running a TWRP recovery with root adb, or from the live device tree it booted with
(`/sys/firmware/fdt`, decompiled). Device dumps live outside this repository in
`~/Dokumenty/darwino1s/research-o1s/`.

## 1. What upstream is

ios-sweet boots Apple's open-source XNU (xnu-8796, iOS 16 generation) on a Redmi Note
10 Pro (SM7150, Snapdragon 732G, Kryo 470 = 2xA76 + 6xA55, ARMv8.2, no PAC) and runs the
unmodified iPhone X iOS 16.7.16 (20H392) userland on top, from a HFS+ volume in the
`userdata` partition. It reaches the SpringBoard home screen with CPU rendering.

Components:

| Layer | Upstream implementation |
| --- | --- |
| Boot | `shim/`: bare-metal C+asm packed as an Android boot.img v2, started by `fastboot boot`. Sets its own 16K-granule MMU identity map, reads the live FDT for the initrd, copies the SWEETXNU payload (kernel + ADT + boot-args) to its physical base and jumps with `x0 = boot_args`. |
| Kernel | XNU built for a new `SWEET` MACHINE_CONFIG (arm64, 16K pages, GICv3, generic ARMv8). 81 patches; patch 0058 vendors Apple IOHIDFamily sources. |
| Platform | `SweetPlatformExpert` (IODTPlatformExpert), `SweetCPU` (legacy IOCPU + PSCI SMP), `AppleCLCD`/`IOMobileFramebuffer` + `IOCoreSurfaceRoot` (`SweetSurface`), `AppleKeyStore` stub, `IOWatchdog`, HID services, built-in AMFI/Sandbox MAC policies. |
| Storage | `bsd/dev/sweet_ufs.c`: polled UFSHCI driver reusing the Qualcomm UFS host state left by ABL; GPT lookup; 512-byte BSD sectors over 4K device blocks; read/write with a 1 MiB bounce buffer. |
| Root fs | Apple OSS HFS+ built into the kernel; iOS root built on a PC from the iPhone X IPSW with `tools/mkiosroot.sh` and tweaked by `tools/sweet-root-tweaks.py`. |
| Userland | iPhone X 16.7.16 root + dyld shared cache, iPhone X identity (`D22AP`/`iPhone10,3`) in the generated ADT, launchd/backboardd/SpringBoard with permissive signing. |

## 2. o1s hardware, verified on the device

| Item | Value (source) |
| --- | --- |
| Model / SoC | SM-G991B, Exynos 2100 (S5E9840), ARMv8.2-A (`samsung,exynos2100`) |
| CPU | 8 cores, 3 clusters: 4x Cortex-A55 (MPIDR 0x000-0x300, part 0xd05), 3x Cortex-A78 (0x400-0x600, 0xd41), 1x Cortex-X1 (0x700, 0xd44). Note: the brief said "A78 and A55"; the X1 is real. |
| RAM | 8 GB LPDDR5 (MemTotal 7.2 GiB). Physical DRAM is NOT a single low bank: ~1.7 GB scattered in 0x80000000-0xFFFFFFFF plus the bulk at 0x880000000-0x9FFFFFFFF (`/proc/iomem`, many reserved holes) |
| GIC | GICv3, GICD 0x10200000 (64K), GICR 0x10240000 (2M), PPIs standard ARM numbering |
| Timer | 26 MHz (0x18CBA80), arch timer PPI 11 = virtual timer INTID 27 (in use by Linux), PPI 14 = physical |
| PSCI | v1.0, **conduit `hvc`** (Exynos EL2 "uh" firmware; not `smc` like Qualcomm) |
| UFS | Samsung Exynos UFS host `ufs@0x13100000` (UFSHCI), 4 KiB logical sectors, LUN0 119 GiB, DMA-coherent |
| Storage layout | GPT, 4K sectors: boot sda13 (64M), vendor_boot sda14, recovery sda15 (64M), super sda28, userdata sda34 (~106 GiB) |
| PMIC | Samsung S2MPS23 through ACPM MFD (`acpm_mfd_bus@15960000`, i2c-14). Power key = s2mps23-key |
| Touch | Samsung LSI `slsi_ts` S6SY792 ("SE180131L1", fw `y792_o1.bin`) at i2c 0x48 on `hsi2c@105D0000`, IRQ SPI 524, rails tsp_io = LDO27, tsp_avdd = LDO21 |
| Display | Exynos DECON 0x19F00000-0x19F03000, DSIM 0x19EC0000, DPHY 0x15860000; bootloader framebuffer at **0xfa000000** (`s3cfb.bootloaderfb`), panel 1080x2400, lcdtype 0x0A10104 |
| GPU | Mali-G78 MP14 at 0x18500000 |
| UART | Samsung UART 0x10540000 (`ttySAC0`) exists; console is `ram` |
| Bootloader | Samsung S-Boot, G991BXXSJHZC2, unlocked (`verifiedbootstate=orange`). No `fastboot boot`; images are flashed via Odin/Heimdall/TWRP. Stock boot.img is Android boot header **v3**; the TWRP recovery image is **v2** and boots, so the loader accepts both. |
| Firmware DT | supplied by S-Boot (base DT + dtbo overlay idx 7); initrd via `/chosen/linux,initrd-start/end` (0x84080000 in recovery) |

## 3. Qualcomm-specific components in upstream, and their o1s replacement

| Upstream | Location | o1s dependency | Replacement |
| --- | --- | --- | --- |
| ABL boot chain / fastboot boot | `shim/build.sh`, README | None on Samsung | Flash shim boot.img to boot/recovery via Odin/Heimdall/TWRP; S-Boot passes FDT + initrd exactly like ABL |
| PSCI via `smc` | shim `smc()`, patch 0065 | Exynos uses `hvc` | PSCI wrapper selects `hvc` on o1s |
| GICD 0x17A00000 / GICR 0x17A60000 | shim, `mkadt.py`, SWEET.h | Exynos GIC at 0x10200000/0x10240000 | New constants; same GICv3 code |
| VTIMER INTID 19 | SWEET.h, mkadt | Exynos standard PPI 11 -> INTID 27 | New constant (ADT property already platform-driven) |
| Qualcomm UFS host (UFSHCI at 0x1d84000) | `shim/ufs.c`, patches 0028-0034, 0047, 0069 | Exynos UFS at 0x13100000; DMA coherent; 4K logical sectors | New `o1s_ufs.c` reusing the UFSHCI command engine concept, Exynos PHY/UNIPRO bring-up if S-Boot powers it down |
| RPMh regulators | sweet_rpmh.c (0062) | S2MPS23 via ACPM mailbox | New ACPM client driver |
| SPMI arbiter (PM6150/PM6150L) | sweet_keys.c, sweet_spmi.c | S2MPS23 on ACPM I2C | Power key via s2mps23 through ACPM; volume keys via GPIO keys |
| TLMM GPIO / GENI I2C (SE7) | sweet_touch.c (0060/0062/0063) | Samsung pin controller + HSI2C 0x105D0000 | New HSI2C driver + SLSI touch protocol |
| Goodix GT9896 / Focaltech protocol | sweet_touch.c | S6SY792 | New SLSI y792 protocol (vendor kernel source needed) |
| Qualcomm DWC3 USB (0x0a600000, QUSB2 PHY) | 0072-0077, 0081 | Exynos DWC3 at 0x10E00000 + Exynos PHY | New USB driver |
| ABL splash framebuffer 0x9c000000 | shim, `mkadt.py`, fbcon | 0xfa000000 | New constant; DECON/DSIM driver later |
| Qualcomm bootloader framebuffer handoff | `SweetFramebuffer.cpp` | Panel may be command-mode (DECON needs a commit) | Verify by writing pixels; if frozen, add a minimal DECON+DSIM kick or use UART |
| IMEM restart reason / PSHOLD | shim `reset()` | Samsung uses different reboot registers | Use PSCI SYSTEM_RESET via hvc; watchdog must be handled (S-Boot watchdog s3c2410_wdt, pet 5s!) |
| Qualcomm XPU carve-outs | phys_base choice | Exynos reserved-memory map differs | Pick XNU RAM from the live reserved-memory map |

## 4. Reusable upstream parts (no o1s change)

- Generic XNU bring-up: 0001/0002/0005/0007/0008/0009/0011/0013/0014, PRNG, pthread,
  BearSSL AES/MD5/SHA1/SHA2, mockfs, built-in HFS+, AMFI/Sandbox stand-ins,
  entitlements, bindfs, AppleKeyStore stub, IOWatchdog, crash logging, persistent log,
  sampler, IOSurface/IOMFB ABI, HID event services (0058; SweetHID.cpp is generic),
  iPhone X identity (0059), display-size presentation (0061), pid_hibernate,
  touch edge semantics, network tracing.
- The iOS root image pipeline (`mkiosroot.sh`, `sweet-root-tweaks.py`) is device-independent
  (only the boot-args and /chosen properties change).

## 5. o1s-specific work packages

1. **Shim** (first): new board constants, `hvc` PSCI, GIC/timer/UFS probe at Exynos
   addresses, framebuffer at 0xfa000000, print EL/MPIDR/16K support/CNTFRQ/CNTVOFF.
   Pack as boot.img v2 and v3; flash to BOOT (recovery stays as rescue) only with the
   user's explicit confirmation. This directory contains it.
2. **XNU platform config**: `MASTER.arm64.o1s` = sweet's minus `config_ext_resolver`
   (already dropped) plus nothing new; new `O1S.h` board header (GIC, timer, max CPUs 8).
3. **CPU/SMP**: SweetCPU equivalent for 3 clusters, MPIDR Aff1=cluster, PSCI hvc,
   8 CPUs; keep the homogeneous-SMP simplification initially (scheduler will not know
   A55/A78/X1 differ).
4. **Memory**: choose XNU phys_base from the live reserved-memory map (largest free
   range in the high bank; candidate 0x8BB600000..0x99BBFFFFF = 3.51 GiB, verified in
   recovery; must be recomputed at runtime because reserved-memory depends on boot mode).
5. **UFS**: Exynos UFS host driver. Reuse UFSHCI command handling from sweet_ufs.c;
   add Exynos PHY/UNIPRO init if the link is not left up; 4K logical sectors;
   coherent DMA (no cache flushing).
6. **Display**: verify bootloader fb; then DECON+DSIM driver for the AMOLED panel.
7. **Input**: HSI2C driver + SLSI touch protocol; s2mps23 power key; GPIO volume keys.
8. **Power**: ACPM client for regulators (tsp rails etc.) and battery.
9. **USB**: Exynos DWC3 for live log/USB networking.
10. **Userland**: identical iPhone X root; boot-args adapted (no Qualcomm drivers).

## 6. Boot-path risks found

- Samsung S-Boot is picky about boot images; the recovery partition demonstrably
  accepts a v2 image and the boot partition ships v3. Keep both packaging options.
- The hardware watchdog (s3c2410_wdt) is armed by S-Boot; the shim must disable or
  pet it early, or the phone resets before XNU is up.
- PSCI is `hvc`; any leftover `smc` call traps to EL3 and may kill the phone.
- The panel may be command-mode: writing to the bootloader framebuffer may show
  nothing until DECON/DSIM is kicked.
- DRAM is mostly above 32 GB of physical address space; the shim/XNU phys_base and
  the payload copy must handle 36-bit+ addresses (PARange check).
- GPT backup header on this unit is inconsistent (main OK, backup CRC bad). Never
  repair it from this project; the main table is authoritative.
