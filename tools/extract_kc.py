#!/usr/bin/env python3
"""Extract and decompress all 4 iPad kernelcaches."""
import struct, zlib, os, sys

try:
    from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes
    HAS_CRYPTO = True
except ImportError:
    HAS_CRYPTO = False
    print("WARNING: cryptography not installed, can only handle unencrypted kernelcaches")

# standalone use: extract_kc.py <dir with ipad2_935/kernelcache.release.k94 ...>; scripts/mkrootfs.py imports the helpers
BASE = OUT = sys.argv[1] if len(sys.argv) > 1 else os.getcwd()

TARGETS = [
    # (subdir, filename, iv, key, outname)
    ("ipad2_935", "kernelcache.release.k94",
     "56d2464baa039e7255f59883a4976333",
     "1f320c913017fa329c9766c72e059b856f3f2cb61a57375e9435b0fdf4d385c7",
     "kernelcache.k94.935.macho"),
    ("ipad2_613", "kernelcache.release.k94",
     "c3e3ba1bb5627935d508c9fdf2490eba",
     "c835455a98365c5c0dda77348109a0e88faea4e4d879a0f07a4bece7b4cc64ac",
     "kernelcache.k94.613.macho"),
    ("ipad4_1034", "kernelcache.release.ipad3b",
     None, None,  # unencrypted on iOS 10
     "kernelcache.ipad3b.1034.macho"),
    ("ipad4_613", "kernelcache.release.p102",
     "13c170f0d635d95f44604f4113d861bd",
     "a7855beac303c7b2ad5da302495e509e1c3ea94f254b185905559e51663a3f71",
     "kernelcache.p102.613.macho"),
]


def img3_data(blob, iv=None, key=None):
    """Return the DATA payload of an IMG3 file, optionally decrypted."""
    assert blob[:4] == b"3gmI", f"not IMG3: {blob[:4]!r}"
    off = 20
    while off < len(blob):
        magic, total, dlen = struct.unpack_from("<4sII", blob, off)
        if magic == b"ATAD":
            data = blob[off + 12: off + 12 + dlen]
            if iv and key and HAS_CRYPTO:
                padded = (dlen + 15) & ~15
                data = blob[off + 12: off + 12 + padded]
                d = Cipher(algorithms.AES(bytes.fromhex(key)),
                           modes.CBC(bytes.fromhex(iv))).decryptor()
                data = (d.update(data) + d.finalize())[:dlen]
            return data
        off += total
    raise ValueError("no DATA tag in IMG3")


def lzss_decode(src, out_len):
    """Apple/Okumura LZSS: N=4096, F=18, THRESHOLD=2."""
    N, F = 4096, 18
    ring = bytearray(b" " * N)
    r, out, i, flags = N - F, bytearray(), 0, 0
    while i < len(src) and len(out) < out_len:
        flags >>= 1
        if not flags & 0x100:
            if i >= len(src): break
            flags = src[i] | 0xFF00; i += 1
            if i >= len(src): break
        if flags & 1:
            c = src[i]; i += 1
            out.append(c); ring[r] = c; r = (r + 1) & (N - 1)
        else:
            if i + 1 >= len(src): break
            a, b = src[i], src[i + 1]; i += 2
            pos, ln = a | ((b & 0xF0) << 4), (b & 0x0F) + 3
            for k in range(ln):
                c = ring[(pos + k) & (N - 1)]
                out.append(c); ring[r] = c; r = (r + 1) & (N - 1)
    return bytes(out[:out_len])


def unpack_kernel(data):
    """Decompress a complzss-wrapped kernelcache to raw Mach-O."""
    if data[:4] == b"\xfe\xed\xfa\xce":
        print("    already a raw Mach-O")
        return data
    assert data[:8] == b"complzss", f"not complzss: {data[:8]!r}"
    csum, ulen, clen = struct.unpack_from(">III", data, 8)
    print(f"    complzss: compressed={clen}, uncompressed={ulen}")
    macho = lzss_decode(data[0x180:0x180 + clen], ulen)
    assert len(macho) == ulen, f"short LZSS: got {len(macho)}, want {ulen}"
    actual_csum = zlib.adler32(macho)
    if actual_csum != csum:
        print(f"    WARNING: adler32 mismatch: {actual_csum:#x} != {csum:#x}")
    magic, cputype = struct.unpack_from("<II", macho, 0)
    assert magic == 0xFEEDFACE, f"not Mach-O: {magic:#x}"
    assert cputype == 12, f"not ARM: cputype={cputype}"
    return macho


def main():
    for subdir, fname, iv, key, outname in TARGETS:
        inpath = os.path.join(BASE, subdir, fname)
        outpath = os.path.join(OUT, subdir, outname)
        print(f"\n{'='*60}")
        print(f"Processing: {subdir}/{fname}")
        if os.path.exists(outpath):
            sz = os.path.getsize(outpath)
            print(f"  Already extracted: {outpath} ({sz} bytes)")
            continue
        with open(inpath, "rb") as f:
            blob = f.read()
        print(f"  Input: {len(blob)} bytes, magic: {blob[:4]!r}")

        if blob[:4] == b"3gmI":
            print(f"  IMG3 container, {'encrypted' if iv else 'unencrypted'}")
            data = img3_data(blob, iv, key)
            print(f"  DATA payload: {len(data)} bytes, starts: {data[:8]!r}")
        elif blob[:8] == b"complzss":
            data = blob
        elif blob[:4] == b"\xfe\xed\xfa\xce":
            data = blob
        else:
            print(f"  Unknown format: {blob[:16].hex()}")
            continue

        macho = unpack_kernel(data)
        with open(outpath, "wb") as f:
            f.write(macho)
        print(f"  Output: {outpath} ({len(macho)} bytes)")
        # Quick header info
        magic, cpu, subcpu, ftype, ncmds = struct.unpack_from("<IIIII", macho)
        print(f"  Mach-O: cpu={cpu}, subcpu={subcpu:#x}, type={ftype}, ncmds={ncmds}")


if __name__ == "__main__":
    main()
