#!/usr/bin/env python3
"""dscref.py <image-substring> <string> : find Thumb code in a dyld_shared_cache_armv7 image that
loads the address of a C string (movw/movt + add pc pattern). Prints referencing instruction addresses."""
import struct, sys, capstone
import os
D = open(os.environ.get('DSC', os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'build/fw/dyld_shared_cache_armv7')), 'rb').read()
mo, mc, io, ic = struct.unpack_from('<IIII', D, 16)
maps = [struct.unpack_from('<QQQII', D, mo + i * 32) for i in range(mc)]
def a2o(a):
    for ad, sz, fo, _, _ in maps:
        if ad <= a < ad + sz: return a - ad + fo
def image(sub):
    for i in range(ic):
        addr, _, _, po, _ = struct.unpack_from('<QQQII', D, io + i * 32)
        if sub in D[po:D.index(b'\0', po)].decode(): return addr
def sections(base):
    o = a2o(base); ncmds = struct.unpack_from('<I', D, o + 16)[0]; p = o + 28; out = {}
    for _ in range(ncmds):
        cmd, sz = struct.unpack_from('<II', D, p)
        if cmd == 1:
            nsect = struct.unpack_from('<I', D, p + 48)[0]
            for s in range(nsect):
                q = p + 56 + s * 68
                out[D[q:q+16].rstrip(b'\0').decode()] = struct.unpack_from('<II', D, q + 32)
        p += sz
    return out
def refs(sub, s):
    base = image(sub); secs = sections(base)
    ca, cs = secs['__cstring']; ta, ts = secs['__text']
    blob = D[a2o(ca):a2o(ca) + cs]
    targets = set(); i = blob.find(s.encode() + b'\0')
    while i >= 0:
        targets.add(ca + i); i = blob.find(s.encode() + b'\0', i + 1)
    md = capstone.Cs(capstone.CS_ARCH_ARM, capstone.CS_MODE_THUMB); md.skipdata = True
    regs = {}; hits = []
    for ins in md.disasm(D[a2o(ta):a2o(ta) + ts], ta):
        m = ins.mnemonic; ops = ins.op_str.replace(' ', '').split(',')
        try:
            if m.startswith('movw') and ops[1].startswith('#'): regs[ops[0]] = int(ops[1][1:], 0)
            elif m.startswith('movt') and ops[1].startswith('#') and ops[0] in regs: regs[ops[0]] |= int(ops[1][1:], 0) << 16
            elif m.startswith('add') and len(ops) == 2 and ops[1] == 'pc' and ops[0] in regs:
                v = (regs.pop(ops[0]) + ins.address + 4) & 0xffffffff
                if v in targets: hits.append(ins.address)
        except ValueError: pass
    return base, secs, hits
if __name__ == '__main__' and sys.argv[1] != 'dis':
    base, secs, hits = refs(sys.argv[1], sys.argv[2])
    print('image', hex(base), 'text', [hex(x) for x in secs['__text']]); print([hex(h) for h in hits])

def cfstrings():
    out = {}
    for i in range(ic):
        addr, _, _, po, _ = struct.unpack_from('<QQQII', D, io + i * 32)
        try: secs = sections(addr)
        except Exception: continue
        if '__cfstring' not in secs: continue
        a, s = secs['__cfstring']
        for j in range(0, s, 16):
            p, l = struct.unpack_from('<II', D, a2o(a) + j + 8)
            o = a2o(p)
            if o and l < 200: out[a + j] = D[o:o + l].decode('latin1')
    return out

def dis(start, length, cfs):
    md = capstone.Cs(capstone.CS_ARCH_ARM, capstone.CS_MODE_THUMB); regs = {}
    for ins in md.disasm(D[a2o(start):a2o(start) + length], start):
        m = ins.mnemonic; ops = ins.op_str.replace(' ', '').split(','); note = ''
        try:
            if m.startswith('movw') and ops[1].startswith('#'): regs[ops[0]] = int(ops[1][1:], 0)
            elif m.startswith('movt') and ops[1].startswith('#') and ops[0] in regs: regs[ops[0]] |= int(ops[1][1:], 0) << 16
            elif m.startswith('add') and len(ops) == 2 and ops[1] == 'pc' and ops[0] in regs:
                v = (regs.pop(ops[0]) + ins.address + 4) & 0xffffffff
                o = a2o(v)
                note = cfs.get(v) or (repr(D[o:o + 48].split(b'\0')[0])[2:-1] if o else '') or hex(v)
                note += ' @' + hex(v)
        except ValueError: pass
        print(hex(ins.address), m, ins.op_str, ('; ' + note) if note else '')

if __name__ == '__main__' and sys.argv[1] == 'dis':
    dis(int(sys.argv[2], 0), int(sys.argv[3], 0), cfstrings())
