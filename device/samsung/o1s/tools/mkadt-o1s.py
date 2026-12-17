#!/usr/bin/env python3
"""Build the Apple Device Tree for XNU on the Galaxy S21 (o1s, Exynos 2100).

Only what the early boot path actually reads (see ios-sweet NOTES.md and
device/samsung/o1s/docs/PORTING-ANALYSIS.md). Every MMIO address was verified
on the real SM-G991B.

  mkadt-o1s.py OUT.adt [--fdt LIVE.fdt] [--dump] [--highmem]

--fdt  the live device tree read from the phone (e.g. recovery's
      /sys/firmware/fdt). The XNU RAM range is computed from its /memory and
      /reserved-memory nodes: the largest free 32 MiB aligned range. Without
      it, the conservative range verified on 2026-12-17 is used.
--highmem  no effect on o1s (the whole layout is already "high"); kept so the
      same command lines as sweet's mkadt.py work.
"""
import hashlib, os, struct, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import adt  # noqa: E402

# ---- o1s hardware constants (verified on SM-G991B, see board.h/analysis) ----
SOC_BASE = 0x10000000
GICD, GICD_SIZE = 0x10200000, 0x10000
GICR, GICR_SIZE = 0x10240000, 0x200000
FB, FB_SIZE = 0xFA000000, 0x1000000
UFS, UFS_SIZE = 0x13100000, 0x3000
HSI2C, HSI2C_SIZE = 0x105D0000, 0x1000  # touch bus (SLSI S6SY792 at 0x48)
TIMEBASE = 26000000
VTIMER_INTID = 27
# QEMU virt (-M virt,gic-version=3), for offline smoke tests of the kernel:
QEMU_GICD, QEMU_GICR, QEMU_TIMEBASE = 0x08000000, 0x080a0000, 62500000
FB_W, FB_H = 1080, 2400
PANIC_LOG_SIZE = 0x100000
SWEET_ECID = 0x5357454554000001  # 'SWEET' + 1, synthetic (same as sweet)

# Conservative XNU RAM window: inside the largest range that /proc/iomem
# showed free on the real phone (0x8bb600000-0x99bbfffff), 32 MiB aligned,
# far from every observed reservation. The DT-derived free ranges only
# validate it: several carve-outs (modem, secure) are reserved by drivers at
# runtime and never appear in the device tree.
DEFAULT_DRAM_BASE = 0x8C0000000
DEFAULT_DRAM_SIZE = 0x80000000  # 2 GiB
MAX_DRAM_SIZE = 0x80000000      # keep the first bring-up window small

BOOT_MANIFEST_HASH = hashlib.sha384(b'sweet boot manifest').digest()

# iPhone X device tree /product (Apple artifact, kept out of git):
#   tools/remotezip.py IPSW_URL DeviceTree.d22ap.im4p research/ipsw-x/dt
#   ipsw img4 im4p extract .../DeviceTree.d22ap.im4p -o research/ipsw-x/d22ap.adt
D22AP_ADT = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                        '../../../../research/ipsw-x/d22ap.adt')

# CPU topology: 3 clusters (4xA55, 3xA78, 1xX1), MPIDR Aff1:Aff0.
CPUS = [(0x000, 0), (0x100, 0), (0x200, 0), (0x300, 0),
        (0x400, 1), (0x500, 1), (0x600, 1), (0x700, 2)]

u32 = lambda *v: struct.pack('<%dI' % len(v), *v)
u64 = lambda *v: struct.pack('<%dQ' % len(v), *v)
cstr = lambda s: s.encode() + b'\0'


def node(name, props=(), children=()):
    n = adt.Node()
    n.props = [('name', 0, cstr(name))] + [(k, 0, v) for k, v in props]
    n.children = list(children)
    return n


# ---- minimal FDT parser (for the live phone tree) ----
def fdt_parse(blob):
    """Return the tree as nested dicts {'props': {name: bytes}, 'children': {}}."""
    magic, totalsize, off_struct, off_strings = struct.unpack_from('>4I', blob, 0)
    if magic != 0xd00dfeed:
        raise SystemExit('not an FDT')
    p, end = off_struct, totalsize
    root = {'props': {}, 'children': {}}
    stack = [root]
    first = True
    strings = off_strings
    while p < end:
        tok, = struct.unpack_from('>I', blob, p)
        p += 4
        if tok == 1:  # BEGIN_NODE
            nend = blob.index(b'\0', p)
            name = blob[p:nend].decode()
            p = (nend + 4) & ~3
            if first:  # the root node itself, not a child of a dummy root
                first = False
                continue
            child = {'props': {}, 'children': {}}
            stack[-1]['children'][name] = child
            stack.append(child)
        elif tok == 2:  # END_NODE
            stack.pop()
        elif tok == 3:  # PROP
            ln, nameoff = struct.unpack_from('>2I', blob, p)
            p += 8
            nend = blob.index(b'\0', strings + nameoff)
            name = blob[strings + nameoff:nend].decode()
            stack[-1]['props'][name] = blob[p:p + ln]
            p = (p + ln + 3) & ~3
        elif tok == 4:  # NOP
            continue
        elif tok == 9:  # END
            break
    return root


def fdt_cells(root, path):
    """(address-cells, size-cells) of the parent of path components."""
    n = root
    for comp in path:
        n = n['children'][comp]
    ac = struct.unpack('>I', n['props'].get('#address-cells', b'\0\0\0\2'))[0]
    sc = struct.unpack('>I', n['props'].get('#size-cells', b'\0\0\0\1'))[0]
    return ac, sc


def fdt_reg_ranges(root, name, ac, sc):
    """All (base, size) pairs of the reg property of every child node `name*`."""
    out = []
    for key, child in root['children'].items():
        if not (key == name or key.startswith(name + '@')):
            continue
        reg = child['props'].get('reg')
        if not reg:
            continue
        esz = ac + sc
        for i in range(0, len(reg) - esz * 4 + 1, esz * 4):
            vals = struct.unpack_from('>%dI' % esz, reg, i)
            base = 0
            for v in vals[:ac]:
                base = (base << 32) | v
            size = 0
            for v in vals[ac:]:
                size = (size << 32) | v
            if size:
                out.append((base, size))
    return out


def fdt_free_ranges(path):
    """Free DRAM ranges from /memory minus /reserved-memory, merged."""
    blob = open(path, 'rb').read()
    root = fdt_parse(blob)
    mem_ac, mem_sc = fdt_cells(root, [])
    mem = fdt_reg_ranges(root, 'memory', mem_ac, mem_sc)
    # The live DT lists DRAM as many 512 MiB /memory nodes: coalesce them
    # first, or no free fragment could ever exceed one node.
    mem.sort()
    merged = []
    for base, size in mem:
        if merged and base <= merged[-1][1]:
            merged[-1][1] = max(merged[-1][1], base + size)
        else:
            merged.append([base, base + size])
    res = []
    if 'reserved-memory' in root['children']:
        rm = root['children']['reserved-memory']
        rac = struct.unpack('>I', rm['props'].get('#address-cells', b'\0\0\0\2'))[0]
        rsc = struct.unpack('>I', rm['props'].get('#size-cells', b'\0\0\0\1'))[0]
        for child in rm['children'].values():
            reg = child['props'].get('reg')
            if not reg:
                continue
            for i in range(0, len(reg), (rac + rsc) * 4):
                vals = struct.unpack_from('>%dI' % (rac + rsc), reg, i)
                base = 0
                for v in vals[:rac]:
                    base = (base << 32) | v
                size = 0
                for v in vals[rac:]:
                    size = (size << 32) | v
                if size:
                    res.append((base, base + size))
    res.sort()
    free = []
    for lo, hi in merged:
        for rlo, rhi in res:
            if rhi <= lo or rlo >= hi:
                continue
            if rlo > lo:
                free.append((lo, min(rlo, hi)))
            lo = max(lo, rhi)
            if lo >= hi:
                break
        if lo < hi:
            free.append((lo, hi))
    return free


def choose_dram(free, align=0x2000000):
    """Pick the XNU window: the verified default if the FDT does not forbid
    it, else the largest free range (aligned, small head, capped)."""
    lo, hi = DEFAULT_DRAM_BASE, DEFAULT_DRAM_BASE + DEFAULT_DRAM_SIZE
    if any(a <= lo and hi <= b for a, b in free):
        return lo, DEFAULT_DRAM_SIZE
    best = max(free, key=lambda r: r[1] - r[0], default=None)
    if best is None or best[1] - best[0] < 0x10000000:
        raise SystemExit('no usable free DRAM range in the device tree')
    print(f'warning: default window not free in this FDT; using {best[0]:#x}-{best[1]:#x}',
          file=sys.stderr)
    start = (best[0] + align - 1) & ~(align - 1)
    start = (start + 0x2000000 + align - 1) & ~(align - 1)  # room for our payload
    size = min(best[1] - start, MAX_DRAM_SIZE) & ~(align - 1)
    return start, size


def d22ap_product(path=D22AP_ADT):
    """/product properties of the real D22AP tree, minus iBoot placeholders."""
    if not os.path.exists(path):
        print(f'warning: {path} missing, no /product node', file=sys.stderr)
        return None
    root, _ = adt.parse(open(path, 'rb').read())
    for c in root.children:
        if dict((k, v) for k, f, v in c.props).get('name') == b'product\0':
            return [(k, v) for k, f, v in c.props if not f and k not in ('name', 'AAPL,phandle')]
    raise SystemExit(f'{path}: no /product node')


def build(seed=None, fdt=None, highmem=False, qemu=False):
    gicd, gicr, timebase = (QEMU_GICD, QEMU_GICR, QEMU_TIMEBASE) if qemu else (GICD, GICR, TIMEBASE)
    soc_base = 0x01000000 if qemu else SOC_BASE
    fb = 0x9C000000 if qemu else FB  # qemu-sweet.py reads its screen there
    if fdt:
        dram_base, dram_size = choose_dram(fdt_free_ranges(fdt))
    else:
        dram_base, dram_size = DEFAULT_DRAM_BASE, DEFAULT_DRAM_SIZE
    panic_base = dram_base + dram_size - PANIC_LOG_SIZE
    dram_size -= PANIC_LOG_SIZE
    seed = seed if seed is not None else os.urandom(64)
    phandle = iter(range(1, 1000))
    ph = lambda: ('AAPL,phandle', u32(next(phandle)))

    chosen = node('chosen', [
        ph(),
        ('dram-base', u64(dram_base)),
        ('dram-size', u64(dram_size)),
        ('random-seed', seed),
        ('debug-enabled', u32(1)),
        ('embedded-panic-log-size', u32(PANIC_LOG_SIZE)),
        ('firmware-version', cstr('o1s-shim')),
        ('system-firmware-version', cstr('o1s-shim')),
        ('boot-manifest-hash', BOOT_MANIFEST_HASH),
        ('crypto-hash-method', cstr('sha2-384')),
        ('display-scale', u32(3)),
        ('unique-chip-id', struct.pack('<Q', SWEET_ECID)),
        ('chip-id', u32(0x8015)),
        ('certificate-production-status', u32(0)),
        ('effective-production-status-ap', u32(0)),
        ('certificate-security-mode', u32(1)),
        ('effective-security-mode-sep', u32(1)),
    ], [node('memory-map', [ph()]),
        node('asmb', [ph(), ('lp-sip0', u64(0x6f)), ('lp-sip1', u32(1))])])

    cpu_nodes = []
    for mpidr, cluster in (CPUS[:1] if qemu else CPUS):
        cpu = mpidr >> 8
        cpu_nodes.append(node(f'cpu{cpu}', [
            ph(),
            ('device_type', cstr('cpu')),
            ('compatible', cstr('samsung,o1s-cpu') + cstr('ARM,v8')),
            ('reg', u32(mpidr)),
            ('cpu-id', u32(cpu)),
            ('cluster-id', u32(cluster)),
            ('cluster-type', u32(0)),      # homogeneous SMP bring-up
            ('die-cluster-id', u32(cluster)),
            ('cluster-core-id', u32(mpidr & 0xff)),
            ('l2-cache-id', u32(cluster)),
            ('l3-cache-id', u32(0)),
            ('state', cstr('running' if cpu == 0 else 'stopped')),
            ('timebase-frequency', u32(timebase)),
            ('clock-frequency', u32(2200000000 if cluster == 2 else 2100000000 if cluster == 1 else 1704000000)),
            ('bus-frequency', u32(200000000)),
            ('memory-frequency', u32(3200000000)),
            ('peripheral-frequency', u32(timebase)),
            ('fixed-frequency', u32(timebase)),
        ]))
    cpus = node('cpus', [ph(), ('#address-cells', u32(1)), ('#size-cells', u32(0))], cpu_nodes)

    gic = node('gic', [
        ph(),
        ('compatible', cstr('arm,gic-v3')),
        ('interrupt-controller', b''),
        ('virtual-timer-intid', u32(VTIMER_INTID if not qemu else 27)),
        ('reg', u64(gicd - soc_base, GICD_SIZE, gicr - soc_base, GICR_SIZE)),
    ])
    arm_io = node('arm-io', [
        ph(),
        ('device_type', cstr('sweet-io')),
        ('compatible', cstr('sweet-io') + cstr('arm-io')),
        ('#address-cells', u32(2)),
        ('#size-cells', u32(2)),
        ('ranges', u64(0, soc_base, 0x100000000 - soc_base)),
    ], [gic,
        node('wdt', [ph(), ('no-pmu', u32(1))]),
        node('disp0', [
            ph(),
            ('device_type', cstr('display-subsystem')),
            ('compatible', cstr('sweet,display')),
            ('canvas-width', u32(1125)),
            ('canvas-height', u32(2436)),
        ])])

    fbcon = node('sweet-fbcon', [
        ph(), ('reg', u64(fb, FB_SIZE)), ('width', u32(FB_W)),
        ('height', u32(FB_H)), ('stride', u32(FB_W * 4)),
    ])
    ufs = node('o1s-ufs', [
        ph(), ('compatible', cstr('samsung,exynos-ufs')), ('reg', u64(UFS, UFS_SIZE)),
    ])
    touch = node('o1s-touch', [
        ph(), ('compatible', cstr('samsung,slsi-ts')), ('reg', u64(HSI2C, HSI2C_SIZE)),
    ])
    defaults = node('defaults', [ph(), ('no-effaceable-storage', u32(1))])
    buttons = node('buttons', [
        ph(),
        ('button-names', cstr('volup') + cstr('voldown') + cstr('hold')),
        ('home-button-type', u32(2)),
        ('opposed-power-vol-buttons', u32(1)),
    ])
    product_props = d22ap_product()
    product = [node('product', [ph()] + product_props)] if product_props else []
    pram = node('pram', [ph(), ('reg', u64(panic_base) + u64(PANIC_LOG_SIZE))])

    # compatible[0] = hw.model/hw.target (D22AP), model = hw.machine (iPhone10,3).
    # 'samsung,o1s' is what the o1s platform expert matches.
    return node('device-tree', [
        ph(),
        ('compatible', cstr('D22AP') + cstr('iPhone10,3') + cstr('samsung,o1s') + cstr('samsung,exynos2100') + cstr('AppleARM')),
        ('model', cstr('iPhone10,3')),
        ('target-type', cstr('D22')),
        ('target-sub-type', cstr('D22AP')),
        ('manufacturer', cstr('Apple Inc.')),
        ('#address-cells', u32(2)),
        ('#size-cells', u32(2)),
    ], [chosen, defaults, cpus, arm_io, fbcon, buttons, pram] + product + [ufs, touch])


if __name__ == '__main__':
    args = sys.argv[1:]
    fdt = args[args.index('--fdt') + 1] if '--fdt' in args else None
    root = build(fdt=fdt, highmem='--highmem' in args, qemu='--qemu' in args)
    blob = adt.serialize(root)
    out = [a for a in args if not a.startswith('--') and a != fdt][0]
    open(out, 'wb').write(blob)
    if '--dump' in args:
        adt.dump(adt.parse(blob)[0])
    print(f'{out}: {len(blob)} bytes', file=sys.stderr)
