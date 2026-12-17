#!/usr/bin/env python3
"""Extract an IM4P payload (e.g. DeviceTree.d22ap.im4p) and LZFSE-decompress it.

  im4p-extract.py IN.im4p OUT

IM4P = "IM4P" | u32 BE header length | header (length-prefixed strings) |
payload. The payload is often LZFSE-compressed (starts with bvx2/bvx-/bvxn);
the system lzfse tool decodes it. The result for a DeviceTree im4p is the
Apple Device Tree that tools/mkadt-o1s.py reads for /product.
"""
import struct, subprocess, sys, tempfile, os


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    blob = open(sys.argv[1], 'rb').read()
    if blob[:4] == b'IM4P':
        hlen = struct.unpack('>I', blob[4:8])[0]
        payload = blob[8 + hlen:]
    else:
        # Some IPSWs wrap the im4p in ASN.1/DER; find the payload by its magic.
        for magic in (b'bvx2', b'bvx-', b'bvxn', b'\xd0\x0d\xfe\xed'):
            i = blob.find(magic)
            if i >= 0:
                payload = blob[i:]
                break
        else:
            sys.exit('not an IM4P file (no known payload magic)')
    if payload[:4] in (b'bvx2', b'bvx-', b'bvxn'):
        with tempfile.NamedTemporaryFile(delete=False) as t:
            t.write(payload)
            tmp = t.name
        try:
            out = sys.argv[2] + '.tmp'
            subprocess.check_call(['lzfse', '-decode', '-i', tmp, '-o', out])
            os.replace(out, sys.argv[2])
        finally:
            os.unlink(tmp)
    else:
        open(sys.argv[2], 'wb').write(payload)
    print(f'{sys.argv[2]}: {os.path.getsize(sys.argv[2])} bytes')


if __name__ == '__main__':
    main()
