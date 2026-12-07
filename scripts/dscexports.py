#!/usr/bin/env python3
"""Dump every exported symbol of every image in an armv7 dyld_shared_cache (export tries)."""
import struct, sys
d = open(sys.argv[1], 'rb').read()
mapoff, mapcnt, imgoff, imgcnt = struct.unpack_from('<IIII', d, 0x10)
maps = [struct.unpack_from('<QQQII', d, mapoff + 32 * i) for i in range(mapcnt)]
def v2o(a):
    for addr, size, foff, _, _ in maps:
        if addr <= a < addr + size: return a - addr + foff
    return None
def uleb(b, p):
    r = s = 0
    while True:
        c = b[p]; p += 1; r |= (c & 0x7f) << s; s += 7
        if c < 0x80: return r, p
out = set()
for i in range(imgcnt):
    addr, _, _, pathoff, _ = struct.unpack_from('<QQQII', d, imgoff + 32 * i)
    mo = v2o(addr)
    ncmds = struct.unpack_from('<I', d, mo + 16)[0]; p = mo + 28
    segs = {}; exp = None
    for _ in range(ncmds):
        cmd, sz = struct.unpack_from('<II', d, p)
        if cmd == 1:
            name = d[p+8:p+24].rstrip(b'\0'); vm, _, fo = struct.unpack_from('<III', d, p+24); segs[name] = (vm, fo)
        elif cmd in (0x22, 0x80000022):
            exp = struct.unpack_from('<II', d, p + 40)
        p += sz
    if not exp or not exp[1] or b'__LINKEDIT' not in segs: continue
    le_vm, le_fo = segs[b'__LINKEDIT']
    t = d[exp[0]:exp[0] + exp[1]]
    stack = [(0, b'')]
    while stack:
        n, pre = stack.pop()
        if n >= len(t): continue
        tsz, q = uleb(t, n)
        if tsz: out.add(pre.decode('latin1'))
        q += tsz; nch = t[q]; q += 1
        for _ in range(nch):
            e = t.index(b'\0', q); s = t[q:e]; q = e + 1
            o, q = uleb(t, q); stack.append((o, pre + s))
for s in sorted(out): print(s)
