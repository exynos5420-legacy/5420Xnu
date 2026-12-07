#!/usr/bin/env python3
"""kmeta.py <ClassName> <kext_va> <kext_size>: in the k94 kernelcache kext range, find the OSMetaClass object
of ClassName (movw/movt/add-pc refs to the name around a bl) and getMetaClass() stubs returning it. Streaming:
constant memory (the first version kept a whole segment of instructions and OOM-killed the host)."""
import struct, sys, capstone, collections
import os
D = open(os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'build/fw/kernelcache.k94.935.macho'), 'rb').read()
PRELINK_VA, PRELINK_FO = 0x804b7000, 0x46d000
name, kva, ksz = sys.argv[1].encode() + b'\0', int(sys.argv[2], 0), int(sys.argv[3], 0)
blob = D[kva - PRELINK_VA + PRELINK_FO: kva - PRELINK_VA + PRELINK_FO + ksz]
targets = {kva + j for j in range(len(blob)) if blob.startswith(name, j) and blob[j - 1] == 0}
print('name at', [hex(t) for t in targets])
md = capstone.Cs(capstone.CS_ARCH_ARM, capstone.CS_MODE_THUMB); md.skipdata = True
regs = {}; recent = collections.deque(maxlen=8); win = collections.deque(maxlen=4)
metas = {}; getters = []
for ins in md.disasm(blob, kva):
    m = ins.mnemonic; ops = ins.op_str.replace(' ', '').split(',')
    win.append((ins.address, m, ins.op_str))
    try:
        if m.startswith('movw') and ops[1].startswith('#'): regs[ops[0]] = int(ops[1][1:], 0)
        elif m.startswith('movt') and ops[1].startswith('#') and ops[0] in regs: regs[ops[0]] |= int(ops[1][1:], 0) << 16
        elif m.startswith('add') and len(ops) == 2 and ops[1] == 'pc' and ops[0] in regs:
            v = (regs.pop(ops[0]) + ins.address + 4) & 0xffffffff
            recent.append((ops[0], v))
            if v in targets: print('name ref at', hex(ins.address), 'reg', ops[0], 'recent', [(r, hex(x)) for r, x in recent])
        elif m in ('bl', 'blx'):
            r = dict(recent)
            if r.get('r1') in targets and 'r0' in r: metas[r['r0']] = ins.address
            recent.clear()
        elif m == 'bx' and ins.op_str == 'lr' and len(win) == 4:
            a, b, c, _ = win
            if a[1].startswith('movw') and b[1].startswith('movt') and c[1].startswith('add') and 'pc' in c[2]:
                lo = int(a[2].split('#')[1], 0); hi = int(b[2].split('#')[1], 0)
                getters.append((a[0], ((hi << 16 | lo) + c[0] + 4) & 0xffffffff))
    except (ValueError, IndexError): pass
for meta, at in metas.items(): print('metaclass object', hex(meta), 'ctor bl at', hex(at))
for a, v in getters:
    if v in metas: print('getMetaClass', hex(a | 1), '->', hex(v))
