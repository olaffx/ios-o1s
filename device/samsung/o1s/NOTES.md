# o1s port - engineering notes

## 2026-12-17: Phase 1-4, shim

**Hardware research (actual SM-G991B, TWRP recovery, root adb):**

- UFS is the Samsung Exynos host at `0x13100000` (UFSHCI), **4 KiB logical
  sectors** (sgdisk: "Sector size (logical/physical): 4096/4096"), LUN0 119 GiB.
- PSCI is `hvc` (`psci { method = "hvc"; }` in the live FDT) - Exynos runs an
  EL2 firmware ("uh"). Unlike Qualcomm's `smc`.
- GICv3 at `0x10200000`/`0x10240000`; timer 26 MHz; virtual timer = PPI 11 =
  INTID 27 (`/proc/interrupts` GICv3 27 arch_timer).
- CPU: 4xA55 + 3xA78 + 1xX1 (MPIDR Aff1 = cluster 0/1/2, Aff0 = core).
- DRAM: ~1.7 GB in the low 4 GB plus the bulk at `0x880000000-0x9FFFFFFFF`,
  with many reserved holes. XNU phys_base must be chosen from the live
  reserved-memory map, not hardcoded.
- Bootloader framebuffer `0xfa000000` (`s3cfb.bootloaderfb`), panel 1080x2400.
- Boot chain: S-Boot (no `fastboot boot`), boot.img header v3, TWRP recovery
  header v2 boots fine. Flashing goes through Odin/Heimdall/TWRP.
- Hardware watchdog `s3c2410_wdt` (cl0 `0x10050000`, cl1 `0x10060000`) is armed
  by S-Boot (`tmr_margin=80`, `sec_pet=5`).

**Decisions:**

- Keep the upstream `shim/` untouched; the o1s shim is an isolated copy in
  `device/samsung/o1s/shim/` with all board constants in `board.h`. Upstream
  behaviour stays intact and the port can diverge freely.
- PSCI conduit selected by `PSCI_USE_HVC` in `board.h`.
- The shim reports EL/MPIDR/MMFR0/CNTFRQ/CNTVOFF and disables the watchdog
  before any probe, so a wrong assumption cannot silently reset the phone.
- UFS probe keeps upstream's safety rule: the transfer request list is
  verified to be ours before any doorbell is rung.
- The XNU device-tree and phys_base will be derived from the live FDT at boot
  (shim patching ADT properties) rather than hardcoded, because o1s's reserved
  memory depends on the boot mode.

**Build results:**

- `device/samsung/o1s/shim/build.sh` produces `out/Image` (244 KiB) and
  `out/shim-boot-v3.img` (258048 bytes) with the Debian cross toolchain;
  `mkbootimg` v3 accepted it. v2 output needs a DTB argument with this
  mkbootimg build (documented in build.sh).
- Host console render test passes.
- First hardware boot of the shim (user-flashed to BOOT): stuck on the
  Samsung logo. The watchdog was evidently disabled (no reset), so the shim
  probably ran but its framebuffer writes are invisible (panel likely
  command-mode) and the final PSCI reset did not take. Diagnosis is
  ambiguous without a second output channel.

**Next shim iteration (implemented, not yet flashed):**

- Persistent progress markers: `ufs_mark(code)` writes a 4K block at the tail
  of the BOOT partition (`"O1SM" u32 code u32 seq u64 cntpct`) after each
  phase (0x30 UFS, 0x40 MMU, 0x50 PSCI, 0x60 GIC, 0x70 SMP, 0x7f done), so
  the next boot is diagnosable from TWRP with
  `dd if=/dev/block/by-name/boot bs=4096 skip=16376 count=1 | strings`
  even when the screen shows nothing.
- The final reset now falls back to re-arming the Samsung watchdog
  (`WDT_CL0_BASE`) if PSCI SYSTEM_RESET returns, so the phone cannot stay
  stuck.
- New image SHA256 `dde8cc540479f3524bc40508657f6c9028e3052cfd38fa24299eb6f98fbecd84`.
- `tools/mkadt-o1s.py`: the o1s Apple Device Tree generator. XNU RAM window
  defaults to 0x8C0000000 + 2 GiB (inside the range /proc/iomem showed free)
  and is validated against the live FDT parsed with a minimal in-script FDT
  parser; 8 CPU nodes (MPIDR 0x000..0x700, clusters 0/1/2), GIC/timer/UFS/fb
  nodes, iPhone X identity properties. The D22AP /product node needs the
  iPhone X IPSW artifact (not in git), warned and skipped when absent.

**Not yet done:** the new marker image has not been flashed. Recovery (TWRP)
is intact and the stock boot image is on /sdcard/o1s/boot-stock.img.

## 2026-12-17 (later): XNU platform config

- Local XNU baseline: xnu-8796.141.3 (apple-oss-distributions) in
  ~/Dokumenty/darwino1s/xnu-8796; all 81 upstream patches applied (only the
  staged-HFS hunks of 0031/0041 skipped: those sources come from the CI
  stage scripts). Baseline committed there as 6d14416.
- o1s patch series in `xnu/patches/`:
  - `9001-o1s-machine-config.patch`: O1S MACHINE_CONFIG. O1S.h reuses SWEET.h
    (same generic-ARM GICv3/Group-1 bring-up) and overrides the virtual timer
    INTID to 27 and declares `O1S_PSCI_USE_HVC`. board_config.h: MAX_CPUS 8,
    MAX_CPU_CLUSTERS 3. MakeInc.def: O1S machine flags (-march=armv8.2-a+crypto),
    plain arm64 (the X1/A78/A55 have no PAC). config/MASTER.arm64.o1s = sweet's.
  - `9002-o1s-psci-hvc.patch`: PSCI CPU_ON via `hvc` on O1S.
- Both validated with `git apply --check` on the baseline.
- The GIC base addresses and timer INTID reach the kernel through the ADT
  (`tools/mkadt-o1s.py`), so the upstream GIC/timer code is reused unchanged.
- Next: Exynos UFS driver (needs the Samsung/LineageOS exynos2100 kernel
  source as reference), then ACPM PMIC/keys, HSI2C touch, DECON display.
- Kernel source for driver reference: `~/Dokumenty/darwino1s/kernel-exynos2100`
  (haridhayal11/android_kernel_samsung_exynos2100, Samsung 5.4 source for
  Exynos 2100; UFS = drivers/scsi/ufs/ufs-exynos.c on the UFSHCI core,
  PMIC = ACPM MFD, DECON/DSIM, SLSI touch, S2MPS23). Not in git.

## 2026-12-17 (later still): UFS root device for XNU

- `9004-o1s-ufs-root-device.patch`: new `bsd/dev/o1s_ufs.c` (Exynos UFS host
  at 0x13100000, UFSHCI polled command engine reused from sweet_ufs.c,
  verified-list-before-doorbell safety, bounds-checked writes with ufsrw=1,
  GPT partition by name, rd=ufsroot0), plus the build/boot wiring
  (bsd/conf/files, IOKitBSDInit.cpp) and the persistent console log shared
  with serial_console.c (extended to O1S).
- Exynos deltas vs sweet: the device reports 4096-byte logical sectors
  (BSD block size defaults to 4096, no partial-block RMW), the host is
  DMA-coherent (no cache maintenance), and 64-bit DMA is checked against
  CAP.64AS before takeover (XNU's heap is above 4 GiB).
- Validated with git apply --check only; not compiled (a macOS CI run is
  needed; there is no XNU build on this Linux host).
- Next driver: ACPM (PMIC/regulators/keys) or HSI2C + SLSI touch, then DECON.



## 2026-12-17: first o1s kernel CI (repo olaffx/ios-o1s)

- Runner: macos-15-intel is the only Intel macOS runner available (the
  macos-14 label resolves to an unsupported arm64 config; macos-13/macos-14-intel
  have no runner). It has Xcode 16/26 only; the project was developed on Xcode 15.
- Deps: jq/cmake/ninja preinstalled, only gum had to be installed.
- Failure 1: makedefs/MakeInc.def hunk inverted the arm64e guard
  (ifneq on filter) -> -arch arm64e -> pmap.c 'disable_jop' error. Fixed to
  ifeq (also in 9001).
- Failure 2: staging scripts exited for O1S (MACHINE_CONFIG == SWEET).
  Extended to O1S.
- Failure 3: bsd/conf and libkern/conf Makefile.template wrap the HFS and
  BearSSL integration in ifeq(CURRENT_MACHINE_CONFIG,SWEET): O1S compiled
  HFS without the compat header/include paths and would have built the AES
  sources without -mgeneral-regs-only. Patch 9005 extends both to O1S and
  forces CONFIG_PROTECT 0 (no AppleKeyStore is built), plus the protos.h
  sweet_vtimer_intid declaration for O1S (sleh.c).
- Every patch of the o1s series is validated with git apply --check on the
  full upstream baseline before pushing.
- Run 50083047008: ALL sources compile (HFS with the compat view, AES,
  o1s_ufs.c, HID); only the final link failed on _sweet_sample_task:
  osfmk/kern/exception.c's diagnostics block is guarded by
  ARM64_BOARD_CONFIG_SWEET while bsd/dev/sweet_sample.c compiles with the
  family macro SWEET. Patch 9006 extends the guard to O1S.

## 2026-12-17: first o1s kernel built + QEMU smoke test

- CI run 50087909284 SUCCESS: artifact `kernel.development.o1s`
  (17,124,904 bytes, SHA256 d0d365608cdf2eacf35332780d7164620e431206ff87e138489dec2a8f0e8d72)
  in `xnu/out-o1s/`. First XNU build for the O1S machine config.
- QEMU virt smoke test (tools/qemu-sweet.py, o1s QEMU ADT from
  mkadt-o1s.py --qemu): the kernel boots, the fbcon console decodes with 0
  unknown glyphs, then panics: Kernel data abort at pc sha1_init
  <- IOPlatformExpertDevice::generatePlatformUUID(). Cause: the BearSSL
  replacements in libkern/crypto (SHA-1, SHA-2, MD5, AES) are guarded by the
  board macro ARM64_BOARD_CONFIG_SWEET, which O1S does not define, so O1S
  linked Apple's corecrypto paths with a NULL g_crypto_funcs.
- Patch 9007 extends that guard (and 42 more like it in generic kernel
  services: pthread, AMFI, net trace, diagnostics, VM) to O1S. The Qualcomm
  and PMIC drivers stay SWEET-only on purpose.
- Next: rebuild and re-run the QEMU smoke test.
- 9008: HSI2C + SLSI S6SY792 touch driver (`bsd/dev/o1s_touch.c`, polled
  HSI2C at 0x105D0000, event protocol from Samsung's sec_ts driver, reports
  through SweetHIDTouch). ADT node /o1s-touch. Not compiled yet.
- QEMU 200 s run with mockfs ramdisk (sweet-init): no crypto abort any
  more; panics at IOService.cpp:5130 "Assertion failed: iomediaClass
  handshake structure not initialized" - the assert is skipped only for
  the SWEET board macro (a negated guard the 9007 sweep could not match).
  Patch 9009 extends it to O1S. QEMU is doing its job as the offline
  bring-up harness.

## 2026-12-17: Exynos UFS quirks from the Galaxy S7 Exynos port

- Reference: jonte1809/ios-a5xelte (hero2lte branch, Galaxy S7 Edge Exynos
  8890) - an Exynos iOS port that mounts root and execs launchd. Cloned to
  ~/Dokumenty/darwino1s/ios-a5xelte (not in git).
- Its Exynos UFS patch (0204-herolte-exynos-ufs) documents two Samsung UFS
  host quirks (from ufs-exynos.c/ufshcd.c): UTRD response-UPIU and PRDT
  offsets/lengths are in BYTES (UFSHCI_QUIRK_BROKEN_DWORD_UTRD), and PRDT
  entries are limited to PRDT_SET_SIZE(12) = 4 KiB.
- Patch 9010 applies both (plus setting the Exynos UTRL nexus type for the
  SCSI slot 0 before ringing the doorbell, and a VS-register probe print)
  to bsd/dev/o1s_ufs.c.
- Its flashing approach is also adopted: pack into a copy of the stock BOOT
  image instead of synthesizing one. tools/pack-boot.py parses/packs the
  o1s Android v3 boot header (stock BOOT backup required).
  Diagnostic image built: shim/out/o1s-diag-boot.img
  (marker shim + empty ramdisk, SHA256 6a91e07d...e8d1).

## 2026-12-17: shim markers with probe values, DECON liveness

- ufs_mark4(code, v0..v3): the BOOT-partition marker block now carries four
  u32 values after the header ("O1SM" code seq cntpct v0 v1 v2 v3), so a
  probe result survives a reboot even with no display.
- DECON probe in the shim: reads FRAME_COUNT (0x19F00004) twice 20 ms apart
  plus VIDCON0/VIDCON2 and marks code 0x31 with {fc0, fc1, vidcon0,
  vidcon2}. If fc advances, DECON still scans out the bootloader
  framebuffer and fb text should be visible; if it hangs, marker 0x30 is
  the last record.
- New diagnostic image (marker shim + empty ramdisk, packed into the stock
  BOOT header): shim/out/o1s-diag-boot.img SHA256 a808874e...8260.

## 2026-12-17: MILESTONE - o1s kernel boots to userspace in QEMU

- Kernel a901f5ae... (9009, after the IOMedia assert fix), mockfs ramdisk
  (sweet-init), 200 s QEMU virt run: **"*** SWEET userspace: init running
  as PID 1 ***"** with the 5 s heartbeat, no panic.
- This validates the whole O1S platform path offline: machine config,
  GICv3 Group-1, 26 MHz timer/INTID 27 override, CPU/SMP setup, BearSSL
  crypto, HFS/mockfs, BSD init and exec of a user binary.
- Next walls: HFS+ root over the Exynos UFS (driver written), DECON
  display, touch on hardware.

## 2026-12-17: display commit kick (done), power key research (next)

- DECON commit: SHD_REG_UP_REQ at DECON+0x50; writing GLOBAL (bit 31) |
  all 16 windows re-commits the bootloader's configuration with the new
  framebuffer content (no register values change). Implemented in the shim
  probe (marker 0x31 records frame-count deltas before/after and the
  register values) and in AppleCLCD::present for O1S (patch 9011, DECON
  mapped once in start(), never in the vsync timer).
- Power key: it is on the S2MPS23 PMIC, reached only through ACPM (Exynos
  power-management co-processor). Protocol from
  drivers/soc/samsung/acpm (kernel-exynos2100):
  - ACPM IPC registers at 0x15900000 (INTGR0/INTCR0/INTMR0/INTSR0/INTMSR0
    ...), shared SRAM at 0x2039000 (0x41000), initdata at SRAM+0x8000.
  - Channel geometry comes from the firmware's initdata at runtime (tx/rx
    rings with base/size/len and front/rear pointers); commands are 4 u32
    words in the tx ring, sequence number in cmd[0] bits 16-21
    (ACPM_IPC_PROTOCOL_SEQ_NUM), doorbell via the INTGR registers.
  - MFD layer encodes PMIC i2c-style accesses (set_protocol fields
    TYPE/REG/FUNC/RETURN/DEST in acpm_mfd.c).
  - The s2mps23 keys driver reads the PWRON register through that MFD bus.
  Implementing the XNU ACPM client is the next task; the Linux source is
  the reference and the SRAM geometry must be read at runtime.
- Shim flow reordered for userspace boots: the UFS/GPT probe (and DECON
  probe) now run before the payload load, so the persistent markers are
  available even when XNU takes over; loader.c writes marker 0x36 right
  before jumping into XNU. Userspace boot image built:
  shim/out/o1s-userspace-boot.img (stock BOOT header + marker shim + XNU
  a901f5ae + o1s ADT + sweet-init mockfs ramdisk, rd=md0, cpus=8),
  SHA256 42510f82...3673.

## 2026-12-17: real iOS root pipeline started

- Downloaded the exact target IPSW: iPhone X 16.7.16 20H392
  (updates.cdn-apple.com ... iPhone10,3,iPhone10,6_16.7.16_20H392_Restore.ipsw,
  from api.ipsw.me). Host has apfs-fuse, hfsprogs, img2simg, lzfse.
- tools/im4p-extract.py: IM4P payload + LZFSE decode (for the D22AP
  DeviceTree.im4p -> /product ADT node).
- tools/flash-userdata.sh: streams the root image into userdata over adb
  (never has to fit on the phone; erases Android data, --yes required).
- Boot image for the iOS root will use the full iOS boot-args
  (rd=ufsroot0 ufsrw=1 rootrw=1 ignition_level=1 launchd_unsecure_cache=1
  unentitled_ios_sim_launch=1 wdt=-1 wdt_test=no_user_checkin ...).
- IPSW extracted: OS 087-86698-044.dmg, SystemOS 087-86593-047.dmg,
  AppOS 087-86715-047.dmg + DeviceTree.d22ap.im4p.
- im4p-extract.py: the IPSW's DeviceTree.d22ap.im4p is DER-wrapped, not a
  bare IM4P; the payload is found by its LZFSE magic. Extracted d22ap.adt
  (186084 bytes) and mkadt-o1s.py now emits the real /product node
  (62 properties; the ADT grew 10332 -> 13016 bytes).
- mkiosroot.sh needs /usr/sbin:/sbin in PATH (mkfs.hfsplus lives there).
- iOS BOOT image built: shim/out/o1s-ios-boot.img (stock BOOT header +
  marker shim + XNU a901f5ae + o1s ADT + iOS boot-args rd=ufsroot0 ufsrw=1
  rootrw=1 ignition_level=1 launchd_unsecure_cache=1 ...), SHA256
  c23130ab...8f17.
- iOS root image BUILT (2026-12-17): ios16-root-o1s.img (16 GiB, tweaks
  applied) SHA256 c4aad806...6e40; ios16-root-o1s.simg (12.1 GiB sparse)
  SHA256 774f1c6b...75d3. The image has no mobileactivationd container yet
  (created at first boot); the Hactivation path comes from the ADT
  security-status properties.
- flash-userdata.sh expands .simg with simg2img while streaming (dd cannot
  write sparse format).
- Ready to flash: BOOT = shim/out/o1s-ios-boot.img (c23130ab...8f17),
  userdata = ios16-root-o1s.simg (774f1c6b...75d3).
