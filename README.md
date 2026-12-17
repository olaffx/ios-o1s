# ios-o1s

**apple's ios 16 running on a samsung galaxy s21.**

this project ports apple's open-source XNU kernel (xnu-8796, the ios 16 generation) to the samsung galaxy s21 (`o1s`, exynos 2100 / s5e9840). on top of it runs the **unmodified ios 16 iphone x userspace**, using the real iphone x root filesystem and shared cache.

the target device is the galaxy s21 SM-G991B. the project focuses on adapting XNU to the exynos 2100 while keeping the original ios userspace.

## what works

| area | state |
| --- | --- |
| boot | samsung bootloader → custom boot shim → XNU |
| cpu | exynos 2100 (s5e9840), arm64 |
| memory | exynos memory layout |
| storage | UFS storage |
| display | samsung dynamic AMOLED 2X (1080×2400) |
| GUI | SpringBoard, lock screen, home screen, Control Center, notification center, Settings |
| device identity | iphone x (`iPhone10,3` / `D22AP`) |
| activation | hactivation |

## what does not work (yet)

- **navigation:** home gestures and AssistiveTouch Home do nothing yet.
- **no wi-fi, bluetooth, cellular, audio, camera, sensors, GPS or SEP / Face ID.**
- **no GPU:** everything is rendered in software.
- **few apps:** the image only contains the system applications. there's no App Store or Apple ID.
- **security:** AMFI and sandbox policies are not fully implemented.

## how it boots

```text
samsung bootloader (unlocked)
   -> custom boot shim
      -> XNU Mach-O + generated Apple Device Tree (ADT) + boot-args
         -> XNU
            -> exynos platform initialization
               -> UFS root filesystem
                  -> dyld + shared cache
                     -> launchd -> daemons -> backboardd + SpringBoard
```

the boot shim handles the initial boot environment and loads the XNU payload. the Apple Device Tree provides the hardware information required by the ios kernel.

## how to do it yourself

you need a samsung galaxy s21 (`SM-G991B`, `o1s`, exynos 2100) with an **unlocked bootloader**, a linux PC and a github account for the kernel build.

the project uses apple's open-source XNU (`xnu-8796`) and the iphone x ios 16 userspace.

**everything on `userdata` may be lost. back up your device before proceeding.**

### 0. back up the phone

back up your important partitions before experimenting.

keep device-specific calibration data and partition backups outside git. don't upload them to the repository.

### 1. build the kernel

the kernel is based on apple's open-source XNU (`xnu-8796`).

the exynos 2100 needs its own platform implementation, including:

- memory initialization
- interrupt handling
- CPU initialization
- timer support
- UFS storage
- display initialization
- touchscreen support

### 2. build the ios root image

download the iphone x (`iPhone10,3`) ios 16 IPSW from apple.

the root filesystem uses the iphone x system volume and shared cache, together with the system frameworks and launch daemons required by ios.

ios firmware is not included in this repository.

### 3. build the boot image

the boot image contains the custom shim, XNU kernel and generated Apple Device Tree.

the shim prepares the boot environment, loads the payload and transfers execution to XNU.

### 4. boot

boot the custom image using the unlocked samsung bootloader.

the original samsung firmware should remain available for recovery.

## repository layout

| path | what |
| --- | --- |
| `shim/` | custom boot shim |
| `xnu/` | XNU kernel source and patches |
| `xnu/patches/` | XNU patches |
| `.github/workflows/` | kernel CI builds |
| `tools/` | build and debugging utilities |
| `NOTES.md` | development notes and hardware research |

## key hardware facts

- device: samsung galaxy s21 (`o1s`)
- model: `SM-G991B`
- SoC: exynos 2100 (`S5E9840`)
- CPU: 1× Cortex-X1, 3× Cortex-A78, 4× Cortex-A55
- GPU: Mali-G78 MP14
- RAM: 8 GB
- storage: UFS
- display: 1080×2400 dynamic AMOLED 2X
- kernel: Linux 5.4 (stock vendor baseline)

## credits

built on apple's open-source releases (XNU and related kernel components), samsung's published kernel sources and exynos platform documentation.

ios itself is apple's proprietary software and is not distributed here.
