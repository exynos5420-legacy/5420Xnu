# Deriving the jailbreak kernel-patch offsets

`mkxnu5420.py:apply_jb_patches()` applies the daibutsu / EverPwnage code-signing
and sandbox patches statically to the 13G36 iPad2,2 kernelcache
(`xnu-3248.61.1 S5L8940X`). Because we build the kernelcache and nothing checks
its signature, we bake in at build time the same patches a real untether applies
to the live kernel via an exploit.

The offsets are not guessed. They come from compiling LukeZGD's EverPwnage
patchfinder on the host and running it against this exact kernelcache:

    git clone --depth 1 https://github.com/LukeZGD/EverPwnage
    cp EverPwnage/ios8-jailbreak/daibutsu/{patchfinder.c,patchfinder.h,mac_policy_ops.h} tools/jb/
    # build a flat in-memory image of the kernelcache (segments placed at vmaddr-kbase):
    #   kbase = 0x80001000, see mkxnu5420.py v2p()
    gcc -O1 -w -std=gnu11 tools/jb/pf_host.c tools/jb/patchfinder.c -o /tmp/pf_host
    /tmp/pf_host flat.bin 80001000 1293000

`PE_i_can_has_debugger_1/2` are version-keyed tables inside EverPwnage's
`jailbreak.c` (isA5 + "3248.61" branch -> 0x3a82c4 / 0x456070, +kbase).

The patchfinder (patchfinder.c / patchfinder.h / mac_policy_ops.h) is GPL and
lives in EverPwnage; it is not vendored here. Only `pf_host.c` (the harness) is.
