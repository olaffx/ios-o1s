#!/usr/bin/env python3
"""Pack the o1s shim (or any arm64 Image + payload) into a copy of the stock
Samsung BOOT image, the way the Galaxy S7 Exynos port packs its loader.

  pack-boot.py info  STOCK_BOOT.img
  pack-boot.py pack  STOCK_BOOT.img IMAGE RAMDISK OUT.img [--cmdline "..."]

The stock o1s BOOT image is Android boot header v3:
  magic[8] "ANDROID!" | kernel_size | ramdisk_size | os_version |
  header_size | reserved[4] | header_version | cmdline[1536]
followed by page-aligned kernel and ramdisk. The bootloader's header fields
are preserved (only the sizes change), so S-Boot sees the same kind of image
it always boots. IMAGE is the shim's raw arm64 Image; RAMDISK is the
SWEETXNU payload it loads (or an empty cpio).

Flashing is done from TWRP (dd/Install Image) by the user, never here.
"""
import struct
import sys

PAGE = 4096
V3_CMDLINE = 1536


def pad4k(b):
    return b + b'\0' * (-len(b) % PAGE)


def parse(blob):
    magic = blob[:8]
    assert magic == b'ANDROID!', 'not an Android boot image'
    ksize, rsize, osver, hsize = struct.unpack_from('<4I', blob, 8)
    hver, = struct.unpack_from('<I', blob, 0x28)
    if hver != 3:
        raise SystemExit(f'header version {hver}: this tool handles the o1s stock v3 layout')
    cmdline = blob[0x2c:0x2c + V3_CMDLINE].split(b'\0')[0].decode(errors='replace')
    koff = PAGE
    roff = koff + ((ksize + PAGE - 1) // PAGE) * PAGE
    return dict(ksize=ksize, rsize=rsize, osver=osver, hsize=hsize,
                cmdline=cmdline, koff=koff, roff=roff)


def info(path):
    blob = open(path, 'rb').read()
    h = parse(blob)
    print(f'{path}: kernel {h["ksize"]} bytes at 0x{h["koff"]:x}, '
          f'ramdisk {h["rsize"]} bytes at 0x{h["roff"]:x}, os_version 0x{h["osver"]:x}')
    print(f'  cmdline: {h["cmdline"]}')


def pack(stock, image, ramdisk, out, cmdline=None):
    blob = bytearray(open(stock, 'rb').read())
    h = parse(blob)
    img = open(image, 'rb').read()
    rd = open(ramdisk, 'rb').read()
    cl = (cmdline if cmdline is not None else h['cmdline']).encode()
    if len(cl) >= V3_CMDLINE:
        raise SystemExit('cmdline too long')
    hdr = bytearray(PAGE)
    hdr[:8] = b'ANDROID!'
    struct.pack_into('<4I', hdr, 8, len(img), len(rd), h['osver'], h['hsize'])
    struct.pack_into('<I', hdr, 0x28, 3)
    hdr[0x2c:0x2c + len(cl)] = cl
    new = bytes(hdr) + pad4k(img) + pad4k(rd)
    # Keep the stock partition footprint so a dd of the whole file is exact.
    if len(new) < len(blob):
        new += b'\0' * (len(blob) - len(new))
    open(out, 'wb').write(new)
    print(f'{out}: kernel {len(img)}, ramdisk {len(rd)}, {len(new)} bytes '
          f'(stock partition image {len(blob)})')


if __name__ == '__main__':
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    mode = sys.argv[1]
    if mode == 'info':
        info(sys.argv[2])
    elif mode == 'pack':
        args = sys.argv[2:]
        cmdline = None
        if '--cmdline' in args:
            i = args.index('--cmdline')
            cmdline = args[i + 1]
            del args[i:i + 2]
        stock, image, ramdisk, out = args[:4]
        pack(stock, image, ramdisk, out, cmdline)
    else:
        sys.exit(__doc__)
