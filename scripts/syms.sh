#!/bin/sh
# syms.sh: shim symbol table -> build/syms.txt (used by cpu1mon/host/mon.py and scripts/dump.py)
cd "$(dirname "$0")/.." && mkdir -p build
python3 - <<'PY' > build/syms.txt
import sys,importlib.util
sys.argv=['x']
spec=importlib.util.spec_from_file_location('m','tools/mkxnu5420.py');m=importlib.util.module_from_spec(spec);spec.loader.exec_module(m)
_,_,_,syms=m.build_shim(m.STUB_AREA[0], m.p2v(0x212ab000))
for k,v in sorted(syms.items(), key=lambda x:x[1]): print(f"{v:#010x} {k}")
PY
