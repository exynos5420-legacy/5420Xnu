#!/usr/bin/env python3
"""patch_wifid.py: wifid (iOS 9.3.5 iPad2,2) - don't require en0 in configd's State:/Network/Interface list
(configd never lists the shim's en0): both miss branches go to the IOKit lookup (IOBSDNameMatching) at 0x4d042.
Then ad-hoc re-sign (ident com.apple.wifid, original entitlements) -> work/re/wifid.patched + .cdhash."""
import struct, subprocess, tempfile, os
src, out = 'work/re/wifid', 'work/re/wifid.patched'
d = bytearray(open(src, 'rb').read())
TEXT_VA, TEXT_FO = 0x4000, 0     # __TEXT vmaddr / fileoff, checked below
def asm(addr, text):
    with tempfile.TemporaryDirectory() as t:
        s = os.path.join(t, 'a.s'); o = os.path.join(t, 'a.o'); b = os.path.join(t, 'a.bin')
        open(s, 'w').write('.syntax unified\n.thumb\n.org 0\n' + text + '\n')
        subprocess.run(['arm-none-eabi-as', '-march=armv7-a', '-mthumb', s, '-o', o], check=True)
        subprocess.run(['arm-none-eabi-ld', f'-Ttext={addr:#x}', o, '-o', o + '.elf'], check=True)
        subprocess.run(['arm-none-eabi-objcopy', '-O', 'binary', o + '.elf', b], check=True)
        return open(b, 'rb').read()
# segment check
nc = struct.unpack_from('<I', d, 16)[0]; o = 28
while nc:
    cmd, sz = struct.unpack_from('<II', d, o)
    if cmd == 1 and d[o + 8:o + 14] == b'__TEXT':
        TEXT_VA, TEXT_FO = struct.unpack_from('<I', d, o + 24)[0], struct.unpack_from('<I', d, o + 32)[0]
    o += sz; nc -= 1
for va, orig_mn, new in ((0x4cfc6, 'beq.w', 'beq.w 0x4d042'), (0x4d03e, 'beq.w', 'beq.w 0x4d042')):
    off = va - TEXT_VA + TEXT_FO
    code = asm(va, new)
    assert len(code) == 4, code.hex()
    print(hex(va), d[off:off + 4].hex(), '->', code.hex())
    d[off:off + 4] = code
open(out, 'wb').write(d)
h = subprocess.run(['python3', 'm0xnu/tools/codesign.py', out, '--ident', 'com.apple.wifid', '--ent', 'work/re/wifid.ent'],
                   capture_output=True, text=True, check=True).stdout.strip()
open(out + '.cdhash', 'w').write(h + '\n'); print('cdhash', h)
