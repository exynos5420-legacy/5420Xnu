#!/usr/bin/env python3
"""hfsjreplay.py <hfs.img> <out.img>: copy an HFS+/HFSX image and replay its pending journal transactions
(XNU vfs_journal format) into the copy, so tools that ignore the journal (xpwn hfsplus) see the latest state.
Only the copy is written."""
import struct, sys, shutil

src, dst = sys.argv[1], sys.argv[2]
shutil.copyfile(src, dst)
f = open(dst, 'r+b')
f.seek(1024)
vh = f.read(512)
sig, ver, attrs = vh[:2], *struct.unpack('>HI', vh[2:8])
jib_blk = struct.unpack('>I', vh[12:16])[0]
bs = struct.unpack('>I', vh[40:44])[0]
print('volume', sig, 'attrs %08x' % attrs, 'blocksize', bs, 'journal info block', jib_blk)
if not (attrs & 0x2000):
    print('not journaled'); sys.exit(0)
f.seek(jib_blk * bs)
jib = f.read(52)
jflags = struct.unpack('>I', jib[:4])[0]
joff, jsize = struct.unpack('>QQ', jib[36:52])
print('journal flags %x offset %#x size %#x' % (jflags, joff, jsize))
f.seek(joff)
jh = f.read(44)
magic, endian = struct.unpack('<II', jh[:8])
E = '<'
if magic != 0x4a4e4c78:
    magic, endian = struct.unpack('>II', jh[:8]); E = '>'
assert magic == 0x4a4e4c78, 'bad journal magic %x' % magic
start, end, size, blhdr_size, cksum, jhdr_size = struct.unpack(E + 'QQQIII', jh[8:44])
print('jhdr start %#x end %#x size %#x blhdr %#x jhdr_size %d endian %s' % (start, end, size, blhdr_size, jhdr_size, E))
if start == end:
    print('journal empty, nothing to replay'); sys.exit(0)

def jread(off, n):
    out = b''
    while n:
        if off >= size:
            off = jhdr_size
        k = min(n, size - off)
        f.seek(joff + off); out += f.read(k)
        off += k; n -= k
    return out, off

off = start
ntx = nblk = 0
while off != end:
    hdr, _ = jread(off, blhdr_size)
    max_blocks, num_blocks, bytes_used, ck, flags = struct.unpack(E + 'HHIII', hdr[:16])
    if num_blocks == 0 or bytes_used < blhdr_size or bytes_used > size:
        print('bad block list at %#x (num %d used %#x), stopping' % (off, num_blocks, bytes_used)); break
    data_off = off + blhdr_size
    if data_off >= size:
        data_off = jhdr_size + (data_off - size)
    for i in range(1, num_blocks):
        bnum, bsize, nxt = struct.unpack(E + 'QII', hdr[16 + i * 16:32 + i * 16])
        data, data_off = jread(data_off, bsize)
        if bnum == 0xffffffffffffffff:
            continue
        f.seek(bnum * jhdr_size); f.write(data)
        nblk += 1
    ntx += 1
    off = off + bytes_used
    if off >= size:
        off = jhdr_size + (off - size)
print('replayed %d block lists, %d blocks' % (ntx, nblk))
# mark journal empty in the copy
f.seek(joff + 8); f.write(struct.pack(E + 'Q', end))
f.close()
