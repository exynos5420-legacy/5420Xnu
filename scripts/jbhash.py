#!/usr/bin/env python3
"""jbhash.py <root> [out.cdhash]: cdhash of every Mach-O slice under <root> (thin, or every ARM slice of a fat file).
mkrootfs.py --jailbreak uses collect() on the unpacked Cydia bootstrap: those hashes go into the kernel trust cache."""
import os, sys, struct
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../tools"))


def _cdhash(macho_cdhash, data):
    try:
        return macho_cdhash(data).hex()
    except Exception:
        return None


def collect(root):
    import importlib.util
    spec = importlib.util.spec_from_file_location("m", os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                                                    "../tools/mkxnu5420.py"))
    m = importlib.util.module_from_spec(spec); spec.loader.exec_module(m)
    out, unsigned = set(), []
    for dp, dn, fn in os.walk(root):
        for f in fn:
            p = os.path.join(dp, f)
            if os.path.islink(p) or not os.path.isfile(p):
                continue
            d = open(p, "rb").read(); slices = []
            if d[:4] == b"\xce\xfa\xed\xfe":
                slices = [d]
            elif d[:4] == b"\xca\xfe\xba\xbe" and struct.unpack_from(">I", d, 4)[0] < 20:
                for i in range(struct.unpack_from(">I", d, 4)[0]):
                    ct, st, o, sz, al = struct.unpack_from(">5I", d, 8 + i * 20)
                    if ct == 12:
                        slices.append(d[o:o + sz])
            for s in slices:
                h = _cdhash(m.macho_cdhash, s)
                if h: out.add(h)
                else: unsigned.append(p)
    for u in sorted(set(unsigned)):
        print("unsigned (not trusted):", u)
    return sorted(out)


if __name__ == "__main__":
    hs = collect(sys.argv[1])
    if len(sys.argv) > 2:
        open(sys.argv[2], "w").write("\n".join(hs) + "\n")
    print(len(hs), "cdhashes")
