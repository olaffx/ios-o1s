# Installing iOS on o1s - current procedure

Status 2026-12-17: **the o1s port is not yet bootable to iOS.** This document
covers what exists and can be used today, in order, and marks what is still
missing. Nothing here has been tested beyond the steps marked.

## 0. Safety

- Keep TWRP (recovery) installed - it is the rescue path for BOOT.
- The stock boot image is backed up at `/sdcard/o1s/boot-stock.img` on the
  phone and in `research-o1s/device/boot-stock.img` on the PC.
- Never flash bootloaders, modem, EFS or param partitions.
- userdata will be erased when the iOS root is written there.

## 1. XNU kernel (works today)

The kernel builds on GitHub Actions (macOS runners) in
https://github.com/olaffx/ios-o1s:

```sh
gh workflow run xnu.yml -R olaffx/ios-o1s -f machine_config=O1S
gh run watch -R olaffx/ios-o1s
gh run download RUN_ID -R olaffx/ios-o1s -n xnu-kernel -D xnu/out-o1s
```

The artifact `kernel.development.o1s` is the XNU kernel for the O1S machine
config. It boots in QEMU (`tools/qemu-sweet.py`) but does not yet boot on the
phone.

## 2. iOS userland image (the upstream tooling works; needs Apple's IPSW)

The userland is the unmodified iPhone X iOS 16.7.16 (20H392) root, the same
on every port. Download the iPhone10,3 IPSW from Apple, then on Linux with
`apfs-fuse`, `hfsprogs`, `rsync` and sudo:

```sh
tools/mkiosroot.sh OS.dmg SystemOS.dmg AppOS.dmg ios16-root.img 16G
sudo fsck.hfsplus -fy ios16-root.img
sudo mount -t hfsplus -o loop,force ios16-root.img /mnt/iosroot
sudo python3 tools/sweet-root-tweaks.py /mnt/iosroot
sudo umount /mnt/iosroot
img2simg ios16-root.img ios16-root.simg
```

The D22AP device tree comes from the same IPSW (`tools/remotezip.py` +
`ipsw img4`).

## 3. Boot shim and payload (builds; on-device output not yet visible)

```sh
cd device/samsung/o1s/shim && ./build.sh          # diagnostics image
# or with a kernel payload:
python3 tools/mkadt-o1s.py /tmp/o1s.adt --fdt o1s-live.fdt
python3 tools/mkpayload.py xnu/out-o1s/kernel.development.o1s /tmp/o1s.adt /tmp/payload.bin \
    --cmdline 'debug=0xc serial=3 cpus=8 keepsyms=1 -enable_kprintf_spam -noprogress rd=ufsroot0 ufsrw=1 rootrw=1'
cd device/samsung/o1s/shim && ./build.sh /tmp/payload.bin
adb push out/shim-boot-v3.img /sdcard/o1s/
```

Flash from TWRP: Install -> Install Image -> `shim-boot-v3.img` -> BOOT.

Restore: Install Image -> `boot-stock.img` -> BOOT.

## 4. What is still missing before iOS boots on o1s

- [ ] Shim visible output / marker diagnostics on the phone (progress markers
      are in the image; DECON display driver is not).
- [ ] HFS+ root over Exynos UFS in XNU (driver 9004 written, not yet compiled
      in a booting kernel).
- [ ] Touch (HSI2C + SLSI S6SY792), power key (S2MPS23/ACPM), display
      (DECON/DSIM) drivers.
- [ ] iOS root image written to userdata and the kernel booted from it.

Until those are done, flashing the shim only runs the shim's hardware probe
(no iOS). Do not expect SpringBoard yet.
