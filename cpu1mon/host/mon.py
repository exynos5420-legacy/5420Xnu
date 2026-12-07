#!/usr/bin/env python3
"""cpu1mon host side (plain fastboot, serial 'cpu1mon').

  mon.py status | mlog
  mon.py peek ADDR [WORDS]      mon.py poke ADDR VALUE
  mon.py dump ADDR SIZE OUT     raw physical memory -> file
  mon.py fb [OUT.png]           current scanout (FIMD1 win0) -> PNG
  mon.py log [--all]            follow the XNU/shim RAM log (exy_log, address from build/syms.txt)
  mon.py sym NAME [SIZE]        hexdump of a kernel symbol (syms.txt VA -> PA)
  mon.py screen off|on          mon.py wdt off|kick           mon.py reboot [bootloader|edl]
  mon.py tap X Y [ms]           fake touch through the shim's exy_touch_fake (panel pixels 2560x1600)
  mon.py swipe X0 Y0 X1 Y1 [steps]
  mon.py settime                 write host UTC into the S2MPS11 RTC (shim battery tick, next boot reads it)
  mon.py swipen N X0 Y0 X1 Y1 [steps]   N-finger fake swipe (multitouch tests)
  mon.py wifijoin SSID [PASS]     kernel-side Wi-Fi join test (BcmJoin + host WPA2, no wifid)
  mon.py touchmode 0|1           exytouchd path: 0 HID report, 1 IOHIDEventSystem dispatch
  mon.py key home|power|volup|voldown [ms]   fake button press (shim ORs exy_touch_fake.buttons)
"""
import os, struct, subprocess, sys, tempfile, time

SER = os.environ.get("MON_SERIAL", "cpu1mon")
SYMS = os.environ.get("SYMS", os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))), "build/syms.txt"))
VA2PA = 0x60000000


def fb(*args, check=True):
    r = subprocess.run(["fastboot", "-s", SER, *args], capture_output=True, text=True)
    out = r.stdout + r.stderr
    if check and r.returncode:
        sys.exit(out.strip())
    return out


def info_lines(out):
    return [l[len("(bootloader) "):] for l in out.splitlines() if l.startswith("(bootloader) ")]


def read(addr, size):
    fb("oem", "debug", "dump", hex(addr), hex(size))
    with tempfile.NamedTemporaryFile() as t:
        fb("get_staged", t.name)
        return open(t.name, "rb").read()


def syms():
    return {l.split()[1]: int(l.split()[0], 16) for l in open(SYMS)}


def hexdump(base, d):
    for o in range(0, len(d), 16):
        w = d[o:o + 16]
        print(f"{base + o:08x}: " + " ".join(f"{x:08x}" for x in struct.unpack_from(f"<{len(w) // 4}I", w)))


def follow_log(show_all):
    pa = syms()["exy_log"] - VA2PA
    cap = 0x40000
    hdr = read(pa, 8)
    _, pos = struct.unpack("<II", hdr)
    seen = 0 if show_all else pos
    while True:
        _, pos = struct.unpack("<II", read(pa, 8))
        if pos < seen:                      # reboot of the logger
            seen = 0
        if pos > seen:
            if pos - seen > cap:
                seen = pos - cap
            a, b = seen % cap, pos % cap
            if a < b or pos - seen == 0:
                txt = read(pa + 8 + a, b - a)
            else:
                txt = read(pa + 8 + a, cap - a) + (read(pa + 8, b) if b else b"")
            sys.stdout.write(txt.decode("latin1"))
            sys.stdout.flush()
            seen = pos
        time.sleep(0.3)


def peek32(addr):
    return int(info_lines(fb("oem", "peek", hex(addr)))[0].split()[1], 16)


def poke32(addr, v):
    fb("oem", "poke", hex(addr), "%x" % (v & 0xFFFFFFFF))


class Fake:
    """struct exy_touch_state { u32 seq, chip, buttons, count; {u8 id, down; u16 x, y, pad} f[5]; }"""
    def __init__(self):
        self.pa = syms()["exy_touch_fake"] - VA2PA
        self.seq = max(peek32(self.pa), 1000)

    def put(self, down, x, y):
        poke32(self.pa + 16, (x << 16) | (int(down) << 8) | 1)
        poke32(self.pa + 20, y)
        poke32(self.pa + 12, int(down))
        self.seq += 1
        poke32(self.pa, self.seq)

    def put_multi(self, pts):
        """pts: [(x, y), ...] all down (up to 5 fingers); [] = all up"""
        for i in range(5):
            if i < len(pts):
                x, y = pts[i]; poke32(self.pa + 16 + i * 8, (x << 16) | (1 << 8) | (i + 1)); poke32(self.pa + 20 + i * 8, y)
            else:
                v = peek32(self.pa + 16 + i * 8); poke32(self.pa + 16 + i * 8, v & ~0xff00)
        poke32(self.pa + 12, len(pts))
        self.seq += 1
        poke32(self.pa, self.seq)

    def off(self):
        time.sleep(0.3)
        poke32(self.pa, 0)


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    c, a = sys.argv[1], sys.argv[2:]
    if c in ("status", "mlog"):
        print("\n".join(info_lines(fb("oem", c))))
    elif c == "peek":
        print("\n".join(info_lines(fb("oem", "peek", a[0], *(a[1:2])))))
    elif c == "poke":
        fb("oem", "poke", a[0], a[1])
    elif c == "dump":
        open(a[2], "wb").write(read(int(a[0], 0), int(a[1], 0)))
    elif c == "fb":
        from PIL import Image
        out = a[0] if a else "fb.png"
        print(info_lines(fb("oem", "fb"))[0])
        with tempfile.NamedTemporaryFile() as t:
            fb("get_staged", t.name)
            d = open(t.name, "rb").read()
        Image.frombytes("RGBA", (2560, 1600), d, "raw", "BGRA").convert("RGB").save(out)
        print("wrote", out)
    elif c == "log":
        follow_log("--all" in a)
    elif c == "sym":
        va = syms()[a[0]]
        hexdump(va - VA2PA, read(va - VA2PA, int(a[1], 0) if len(a) > 1 else 64))
    elif c == "tap":
        f = Fake(); x, y = int(a[0]), int(a[1])
        f.put(1, x, y); time.sleep((int(a[2]) if len(a) > 2 else 120) / 1000); f.put(0, x, y); f.off()
    elif c == "swipe":
        f = Fake(); x0, y0, x1, y1 = map(int, a[:4]); n = int(a[4]) if len(a) > 4 else 8
        for i in range(n + 1):
            f.put(1, x0 + (x1 - x0) * i // n, y0 + (y1 - y0) * i // n)
        f.put(0, x1, y1); f.off()
    elif c == "settime":
        poke32(syms()["exy_rtc_set_req"] - VA2PA, int(time.time()) + 6)   # applied within one 5 s tick
        time.sleep(7)
        print("rtc dbg", hex(peek32(syms()["exy_rtc_dbg"] - VA2PA + 4) & 0xffffffff))
    elif c == "key":
        pa = syms()["exy_touch_fake"] - VA2PA + 8
        bit = {"home": 1, "power": 2, "volup": 4, "voldown": 8}[a[0]]
        poke32(pa, bit); time.sleep((int(a[1]) if len(a) > 1 else 150) / 1000); poke32(pa, 0)
    elif c == "swipen":     # swipen N X0 Y0 X1 Y1 [steps]: N fingers 200 px apart, moving together
        f = Fake(); n = int(a[0]); x0, y0, x1, y1 = map(int, a[1:5]); st = int(a[5]) if len(a) > 5 else 8
        for i in range(st + 1):
            x = x0 + (x1 - x0) * i // st; y = y0 + (y1 - y0) * i // st
            f.put_multi([(x + k * 200, y) for k in range(n)])
        f.put_multi([]); f.off()
    elif c == "pinch":      # pinch X Y D0 D1 [steps]: two fingers at X+-D, distance D0 -> D1 (horizontal)
        f = Fake(); x, y, d0, d1 = map(int, a[:4]); st = int(a[4]) if len(a) > 4 else 10
        for i in range(st + 1):
            d = d0 + (d1 - d0) * i // st
            f.put_multi([(x - d, y), (x + d, y)])
        f.put_multi([]); f.off()
    elif c == "touchmode":  # touchmode 0|1: exytouchd HID-report path / IOHIDEventSystem dispatch path
        poke32(syms()["exy_touch_mode"] - VA2PA, int(a[0]))
    elif c == "wifijoin":   # wifijoin SSID [PASS]: kernel-side BcmJoin test (no wifid)
        pa = syms()["exy_wifi_testjoin"] - VA2PA
        def put(off, b, n):
            b = b.ljust(n, b"\0")[:n]
            for i in range(0, n, 4): poke32(pa + off + i, int.from_bytes(b[i:i + 4], "little"))
        put(4, a[0].encode(), 36); put(40, (a[1] if len(a) > 1 else "").encode(), 68)
        poke32(pa, 1)
        for _ in range(40):
            time.sleep(1)
            r = peek32(pa)
            if r in (2, 3): break
        print({1: "still running", 2: "LINKED", 3: "failed"}.get(r, hex(r)))
    elif c == "touchoff":
        poke32(syms()["exy_touch_fake"] - VA2PA, 0)
    elif c == "screen":   # FIMD1 WINCON0 ENWIN; via poke so it also works on older monitor builds
        w = peek32(0x14400020)
        poke32(0x14400020, (w & ~1) if a[0] == "off" else (w | 1))
    elif c == "wdt":
        fb("oem", "wdt", a[0])
    elif c == "reboot":
        m = a[0] if a else ""
        fb({"": "reboot", "bootloader": "reboot-bootloader", "edl": "oem reboot-edl"}[m].split()[0],
           *({"edl": ["reboot-edl"]}.get(m, [])), check=False)
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    main()
