#!/usr/bin/env python3
"""mkmasks2x.py: @2x MobileIcons masks for the iPad2 (1x-only) firmware running at scale 2.
Fits a superellipse |x|^n+|y|^n=r^n (iOS 7+ icon shape) to each 1x mask alpha (supersampled,
box-downsampled), then renders the fitted shape at 2x. Outlines = shape minus inset shape."""
import os, sys, numpy as np
from PIL import Image
SS = 8

def load_png(path):
    """Standard PNG via PIL, Apple CgBI (raw deflate, BGRA, premultiplied) by hand."""
    import struct, zlib
    d = open(path, "rb").read()
    if b"CgBI" not in d[:40]:
        return np.asarray(Image.open(path).convert("RGBA")).astype(np.float64)
    o, idat = 8, b""
    while o < len(d):
        ln, t = struct.unpack(">I4s", d[o:o + 8]); body = d[o + 8:o + 8 + ln]
        if t == b"IHDR": w, h, bd, ct = struct.unpack(">IIBB", body[:10])
        if t == b"IDAT": idat += body
        o += 12 + ln
    assert bd == 8 and ct == 6
    raw = zlib.decompress(idat, -15); bpp = 4; stride = w * bpp
    img = np.zeros((h, stride), np.uint8); prev = np.zeros(stride, np.int32); p = 0
    for y in range(h):
        f = raw[p]; line = np.frombuffer(raw[p + 1:p + 1 + stride], np.uint8).astype(np.int32); p += 1 + stride
        out = np.zeros(stride, np.int32)
        for i in range(stride):
            a = out[i - bpp] if i >= bpp else 0; b = prev[i]; c = prev[i - bpp] if i >= bpp else 0
            if f == 0: v = line[i]
            elif f == 1: v = line[i] + a
            elif f == 2: v = line[i] + b
            elif f == 3: v = line[i] + (a + b) // 2
            else:
                pa, pb, pc = abs(b - c), abs(a - c), abs(a + b - 2 * c)
                v = line[i] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)
            out[i] = v & 255
        img[y] = out; prev = out
    px = img.reshape(h, w, 4).astype(np.float64)[:, :, [2, 1, 0, 3]]   # BGRA -> RGBA
    al = px[:, :, 3:4]
    px[:, :, :3] = np.where(al > 0, px[:, :, :3] * 255.0 / np.maximum(al, 1), 0)   # un-premultiply
    return px

def shape(size, n, r, cx, cy, inset=0.0):
    N = size * SS
    c = (np.arange(N) + 0.5) / SS
    x = np.abs(c[None, :] - cx) / (r - inset)
    y = np.abs(c[:, None] - cy) / (r - inset)
    m = (x ** n + y ** n) <= 1.0
    return m.reshape(size, SS, size, SS).mean(axis=(1, 3))

def fit(alpha, outline=False):
    s = alpha.shape[0]; best = None
    for n in np.arange(3.5, 6.01, 0.1):
        for r in np.arange(s / 2 - 1.0, s / 2 + 0.51, 0.05):
            if outline:
                for w in np.arange(0.5, 2.51, 0.1):
                    a = shape(s, n, r, s / 2, s / 2) - shape(s, n, r, s / 2, s / 2, w)
                    e = np.abs(a - alpha).mean()
                    if best is None or e < best[0]: best = (e, n, r, w)
            else:
                e = np.abs(shape(s, n, r, s / 2, s / 2) - alpha).mean()
                if best is None or e < best[0]: best = (e, n, r, 0.0)
    return best

def main(src, dst):
    """src: MobileIcons.framework PNGs (1x, CgBI); dst: where the @2x files go."""
    os.makedirs(dst, exist_ok=True)
    for name, outline in [("AppIconMask~ipad", False), ("SpotlightAppIconMask", False), ("TableIconMask", False),
                          ("NotificationAppIconMask", False), ("TableIconOutline", True), ("NotificationIconOutline", True)]:
        px = load_png(os.path.join(src, name + ".png"))
        a = px[:, :, 3] / 255.0
        rgb = px[:, :, :3][a > 0.5].mean(axis=0) if (a > 0.5).any() else np.zeros(3)
        e, n, r, w = fit(a, outline)
        s2 = a.shape[0] * 2
        a2 = shape(s2, n, 2 * r, s2 / 2, s2 / 2) - (shape(s2, n, 2 * r, s2 / 2, s2 / 2, 2 * w) if outline else 0)
        out = np.zeros((s2, s2, 4), np.uint8); out[:, :, :3] = rgb.astype(np.uint8); out[:, :, 3] = np.clip(a2 * 255 + 0.5, 0, 255)
        base, _, idiom = name.partition("~")
        fn = f"{base}@2x{'~' + idiom if idiom else ''}.png"
        Image.fromarray(out, "RGBA").save(os.path.join(dst, fn))
        print(f"{fn}: n={n:.1f} r={r:.2f} w={w:.1f} mean err={e:.4f} rgb={rgb.astype(int)}")

    # DefaultIcon placeholders: plain Lanczos 2x (no shape to fit)
    for n in ("DefaultIcon-20", "DefaultIcon-29", "DefaultIcon-40", "DefaultIcon-76~ipad"):
        px = load_png(os.path.join(src, n + ".png")).clip(0, 255).astype(np.uint8)
        im = Image.fromarray(px, "RGBA"); w, h = im.size
        b, _, i = n.partition("~")
        im.resize((w * 2, h * 2), Image.LANCZOS).save(os.path.join(dst, f"{b}@2x{'~' + i if i else ''}.png"))


if __name__ == "__main__":
    main(sys.argv[1] if len(sys.argv) > 1 else ".", sys.argv[2] if len(sys.argv) > 2 else "out")
