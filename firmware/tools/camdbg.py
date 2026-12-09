#!/usr/bin/env python3
"""NXO viewfinder diagnostics over USB CDC (single-letter commands in main.cpp, see serialDebugPoll).

Requires pyserial and pillow:  python3 -m venv .venv && .venv/bin/pip install pyserial pillow

  camdbg.py PORT cmd CMD...     sends commands and shows the reply ([S] = status)
                                 s | v EV | w0/w1 | c/t/b/p VAL | r0/r1 | n0/n1 | m VAL | q VAL
                                 x REG (read, hex) | y REG VAL (write, hex) | P (take photo) | A (replay the capture animation on the last photo)
  camdbg.py PORT dump out.png   captures the viewfinder's RGB565 frame (with HUD) and saves it as PNG
  camdbg.py PORT luma [N]       logs N frames of luma/aec/gain and summarizes stability
  camdbg.py PORT jpeg out.jpg   downloads the last photo taken (the one still in RAM)
  camdbg.py PORT ls             lists the files in the SD root
  camdbg.py PORT get NAME DIR   downloads /NAME from the SD into DIR (several NAMEs separated by commas)
  camdbg.py PORT listen [S]     listens for S seconds
  camdbg.py PORT reset [S]      resets the board via DTR/RTS and shows the boot output
"""
import statistics
import sys
import time

import serial
from PIL import Image


def open_port(port):
    s = serial.Serial(port, 115200, timeout=0.2)
    time.sleep(0.1)
    s.reset_input_buffer()
    return s


def send(s, cmd):
    s.write((cmd + "\n").encode())
    s.flush()


def read_lines(s, secs, show=True):
    out, t0 = [], time.time()
    while time.time() - t0 < secs:
        line = s.readline()
        if line:
            line = line.decode(errors="replace").rstrip()
            out.append(line)
            if show:
                print(line)
    return out


def wait_header(s, tag, secs=8):
    t0 = time.time()
    while time.time() - t0 < secs:
        line = s.readline().decode(errors="replace").strip()
        if line.startswith(tag):
            return line.split()
    sys.exit(f"no header {tag}")


def read_exact(s, n):
    s.timeout = 5
    buf = b""
    while len(buf) < n:
        chunk = s.read(n - len(buf))
        if not chunk:
            break
        buf += chunk
    s.timeout = 0.2
    if len(buf) < n:
        sys.exit(f"incomplete transfer: {len(buf)}/{n}")
    return buf


def percentiles(img):
    hist = img.convert("L").histogram()
    total = sum(hist)

    def pct(p):
        acc = 0
        for i, c in enumerate(hist):
            acc += c
            if acc >= total * p:
                return i
        return 255

    return pct(0.01), pct(0.5), pct(0.99)


def dump(s, path):
    send(s, "d")
    hdr = wait_header(s, "[DUMP]")
    w, h, aec, gain, luma, awb = map(int, hdr[1:7])
    buf = read_exact(s, w * h * 2)
    read_lines(s, 0.5, show=False)
    img = Image.new("RGB", (w, h))
    px = img.load()
    rs = gs = bs = 0
    for i in range(w * h):
        hi, lo = buf[2 * i], buf[2 * i + 1]
        r, g, b = hi >> 3, ((hi & 7) << 3) | (lo >> 5), lo & 0x1F
        r8, g8, b8 = (r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2)
        rs += r8; gs += g8; bs += b8
        px[i % w, i // w] = (r8, g8, b8)
    img.save(path)
    n = w * h
    p1, p50, p99 = percentiles(img)
    print(f"saved {path}  {w}x{h}  aec={aec} gain={gain} luma={luma} awb={awb}")
    print(f"mean RGB = ({rs/n:.0f}, {gs/n:.0f}, {bs/n:.0f})   G/R={gs/max(rs,1):.2f} G/B={gs/max(bs,1):.2f}")
    print(f"luminance p1={p1} p50={p50} p99={p99}")


def luma(s, n):
    send(s, f"l{n}")
    vals, t0 = [], time.time()
    while time.time() - t0 < n / 3 + 3 and len(vals) < n:
        line = s.readline().decode(errors="replace").strip()
        if line.startswith("[L]"):
            vals.append(tuple(map(int, line.split()[1:4])))
            print(line)
    if vals:
        lum = [v[0] for v in vals]
        changes = sum(1 for a, b in zip(vals, vals[1:]) if a[1:] != b[1:])
        print(f"frames={len(vals)} mean luma={statistics.mean(lum):.0f} min={min(lum)} max={max(lum)} "
              f"stddev={statistics.pstdev(lum):.0f}  aec/gain changes={changes}")


def jpeg(s, path):
    send(s, "j")
    n = int(wait_header(s, "[JPEG]")[1])
    if n == 0:
        sys.exit("no photo in memory (send P first)")
    buf = read_exact(s, n)
    read_lines(s, 0.5, show=False)
    with open(path, "wb") as f:
        f.write(buf)
    img = Image.open(path)
    p1, p50, p99 = percentiles(img)
    print(f"saved {path} {img.size} {n} bytes   luminance p1={p1} p50={p50} p99={p99}")


def sd_ls(s):
    send(s, "L")
    files, t0 = [], time.time()
    while time.time() - t0 < 10:
        line = s.readline().decode(errors="replace").strip()
        if line.startswith("[LEND]"):
            break
        if line.startswith("[F]"):
            name, size = line.split()[1:3]
            files.append((name, int(size)))
            print(f"{name}\t{size}")
    return files


def sd_get(s, name, outdir):
    send(s, "F/" + name.lstrip("/"))
    n = int(wait_header(s, "[FILE]")[1])
    if n == 0:
        sys.exit(f"not found {name}")
    buf = read_exact(s, n)
    read_lines(s, 0.3, show=False)
    path = f"{outdir}/{name.lstrip('/')}"
    with open(path, "wb") as f:
        f.write(buf)
    print(f"saved {path} {n} bytes")


def reset_board(port):
    s = serial.Serial(port, 115200, timeout=0.2)
    s.dtr = False; s.rts = True
    time.sleep(0.1)
    s.rts = False
    s.close()
    time.sleep(1.5)
    for _ in range(40):
        try:
            return serial.Serial(port, 115200, timeout=0.2)
        except Exception:
            time.sleep(0.25)
    sys.exit("port did not come back after reset")


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    port, cmd, args = sys.argv[1], sys.argv[2], sys.argv[3:]
    if cmd == "reset":
        s = reset_board(port)
        read_lines(s, float(args[0]) if args else 8)
        s.close()
        return
    s = open_port(port)
    try:
        if cmd == "dump":
            dump(s, args[0])
        elif cmd == "luma":
            luma(s, int(args[0]) if args else 40)
        elif cmd == "jpeg":
            jpeg(s, args[0])
        elif cmd == "ls":
            sd_ls(s)
        elif cmd == "get":
            for name in args[0].split(","):
                sd_get(s, name, args[1])
        elif cmd == "listen":
            read_lines(s, float(args[0]) if args else 3)
        elif cmd == "cmd":
            for c in args:
                send(s, c)
                read_lines(s, 0.4)
        else:
            sys.exit(__doc__)
    finally:
        s.close()


if __name__ == "__main__":
    main()
