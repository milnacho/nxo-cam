#!/usr/bin/env python3
# Synthetic, deterministic raw RGB samples to compare the effects pipeline
# without depending on real photos. Usage: make_samples.py <out_dir>
import os, random, sys

def sample(w, h, seed):
    r = random.Random(seed)
    buf = bytearray(w * h * 3)
    for y in range(h):
        for x in range(w):
            i = (y * w + x) * 3
            # base diagonal gradient
            buf[i] = x * 255 // w
            buf[i + 1] = y * 255 // h
            buf[i + 2] = (x + y) * 255 // (w + h)
    # noisy blocks (shadows and midtones) and hard edges (light/dark, cuts for the sort)
    for _ in range(40):
        bw, bh = r.randint(w // 16, w // 4), r.randint(h // 16, h // 4)
        x0, y0 = r.randint(0, w - bw), r.randint(0, h - bh)
        base = [r.randint(0, 255) for _ in range(3)]
        noise = r.choice([0, 12, 40])
        for y in range(y0, y0 + bh):
            for x in range(x0, x0 + bw):
                i = (y * w + x) * 3
                for c in range(3):
                    v = base[c] + (r.randint(-noise, noise) if noise else 0)
                    buf[i + c] = max(0, min(255, v))
    return buf

d = sys.argv[1]
os.makedirs(d, exist_ok=True)
for n, (w, h) in enumerate([(512, 384), (1280, 960)]):
    with open(os.path.join(d, f"s{n}_{w}x{h}.rgb"), "wb") as f:
        f.write(sample(w, h, 1234 + n))
