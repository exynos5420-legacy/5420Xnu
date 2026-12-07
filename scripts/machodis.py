#!/usr/bin/env python3
"""machodis.py <thin armv7 mach-o> <start> <len>: Thumb disassembly with cstring/cfstring and import-stub
names (indirect symbol table) resolved. Streaming, small memory."""
import struct, sys, capstone
D = open(sys.argv[1], 'rb').read()
nc = struct.unpack_from('<I', D, 16)[0]; o = 28
segs, sects, symoff, nsyms, stroff, indoff = [], [], 0, 0, 0, 0
while nc:
    cmd, sz = struct.unpack_from('<II', D, o)
    if cmd == 1:
        va, vs, fo, fs = struct.unpack_from('<4I', D, o + 24); segs.append((va, fs, fo))
        n = struct.unpack_from('<I', D, o + 48)[0]
        for k in range(n):
            so = o + 56 + k * 68
            sn = D[so:so + 16].rstrip(b'\0').decode(); sva, ssz, sfo = struct.unpack_from('<III', D, so + 32)
            r1, r2 = struct.unpack_from('<II', D, so + 68 - 12)
            flags = struct.unpack_from('<I', D, so + 56)[0]; res1 = struct.unpack_from('<I', D, so + 60)[0]
            stub_sz = struct.unpack_from('<I', D, so + 64)[0]
            sects.append((sn, sva, ssz, sfo, flags, res1, stub_sz))
    elif cmd == 2: symoff, nsyms, stroff = struct.unpack_from('<III', D, o + 8)
    elif cmd == 0xB: indoff = struct.unpack_from('<I', D, o + 56)[0]
    o += sz; nc -= 1
def a2o(a):
    for va, fs, fo in segs:
        if va <= a < va + fs: return a - va + fo
def cstr(a):
    f = a2o(a)
    return D[f:D.find(b'\0', f)].decode('latin1') if f else None
names = {}
for sn, sva, ssz, sfo, flags, res1, stub_sz in sects:
    typ = flags & 0xff
    if typ in (6, 7, 8) or sn in ('__picsymbolstub4', '__symbol_stub4', '__stubs'):
        esz = stub_sz if typ == 8 or sn.startswith('__') and stub_sz else 4
        if sn in ('__nl_symbol_ptr', '__la_symbol_ptr', '__got'): esz = 4
        for i in range(ssz // esz):
            idx = struct.unpack_from('<I', D, indoff + (res1 + i) * 4)[0]
            if idx & 0xC0000000: continue
            nstr = struct.unpack_from('<I', D, symoff + idx * 12)[0]
            names[sva + i * esz] = D[stroff + nstr:D.find(b'\0', stroff + nstr)].decode()
cf = {}
for sn, sva, ssz, sfo, *_ in sects:
    if sn == '__cfstring':
        for j in range(0, ssz, 16):
            p = struct.unpack_from('<I', D, sfo + j + 8)[0]; cf[sva + j] = cstr(p)
if sys.argv[2] == 'find':                      # machodis.py bin find "substring": code refs to strings
    want = sys.argv[3].encode()
    tv = {}
    for sn, sva, ssz, sfo, *_ in sects:
        if sn in ('__cstring', '__oslogstring'):
            b = D[sfo:sfo + ssz]; j = b.find(want)
            while j != -1:
                st = b.rfind(b'\0', 0, j) + 1; tv[sva + st] = b[st:b.find(b'\0', j)]; j = b.find(want, j + 1)
    for a, t in list(cf.items()):
        if t and want.decode('latin1') in t: tv[a] = t
    for sn, sva, ssz, sfo, *_ in sects:
        if sn != '__text': continue
        md = capstone.Cs(capstone.CS_ARCH_ARM, capstone.CS_MODE_THUMB); md.skipdata = True; regs = {}
        for ins in md.disasm(D[sfo:sfo + ssz], sva):
            ops = ins.op_str.replace(' ', '').split(',')
            try:
                if ins.mnemonic.startswith('movw') and ops[1].startswith('#'): regs[ops[0]] = int(ops[1][1:], 0)
                elif ins.mnemonic.startswith('movt') and ops[1].startswith('#') and ops[0] in regs: regs[ops[0]] |= int(ops[1][1:], 0) << 16
                elif ins.mnemonic.startswith('add') and len(ops) == 2 and ops[1] == 'pc' and ops[0] in regs:
                    v = (regs.pop(ops[0]) + ins.address + 4) & 0xffffffff
                    if v in tv: print(hex(ins.address), tv[v])
            except ValueError: pass
    sys.exit(0)
start, ln = int(sys.argv[2], 0), int(sys.argv[3], 0)
md = capstone.Cs(capstone.CS_ARCH_ARM, capstone.CS_MODE_THUMB); regs = {}
for ins in md.disasm(D[a2o(start):a2o(start) + ln], start):
    note = ''; ops = ins.op_str.replace(' ', '').split(',')
    try:
        if ins.mnemonic.startswith('movw') and ops[1].startswith('#'): regs[ops[0]] = int(ops[1][1:], 0)
        elif ins.mnemonic.startswith('movt') and ops[1].startswith('#') and ops[0] in regs: regs[ops[0]] |= int(ops[1][1:], 0) << 16
        elif ins.mnemonic.startswith('add') and len(ops) == 2 and ops[1] == 'pc' and ops[0] in regs:
            v = (regs.pop(ops[0]) + ins.address + 4) & 0xffffffff
            note = 'cf"%s"' % cf[v] if v in cf else (names.get(v) or ('"%s"' % cstr(v)[:60] if cstr(v) else hex(v)))
        elif ins.mnemonic in ('bl', 'blx', 'b.w') and ops[0].startswith('#'):
            t = int(ops[0][1:], 0); note = names.get(t, '')
    except (ValueError, TypeError): pass
    print(hex(ins.address), ins.mnemonic, ins.op_str, ('; ' + note) if note else '')
