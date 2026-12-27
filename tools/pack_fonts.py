"""Packs a smooth font of TFT_eSPI (.vlw as a C array) without losing anything, to half its size:
    python tools/pack_fonts.py FONT28.h src/FONT28.h
The sizes stay as they are, the unused seventh word of each character says where its pixels start.
The pixels are coded one by one from their neighbours, see UnpackGlyph() in src/tft_panel.cpp."""
import re, struct, sys, zlib

CELLS = 256 + 256 + 256 + 4                                         # Is it empty, is it full, high half, low half

def kind(v): return 0 if v == 0 else 3 if v == 255 else 1 if v < 128 else 2

def steps(p, w, h):
    """The yes/no questions that give the pixels: (cell, answer)"""
    for i in range(w * h):
        x, y = i % w, i // w
        left = kind(p[i - 1]) if x else 0
        up = kind(p[i - w]) if y else 0
        a = kind(p[i - w - 1]) if x and y else 0
        b = kind(p[i - w + 1]) if y and x + 1 < w else 0
        k = left | up << 2 | a << 4 | b << 6
        yield k, p[i] == 0
        if p[i]:
            yield 256 + k, p[i] == 255
            if p[i] != 255:
                t = 1
                for n in range(7, -1, -1):
                    bit = p[i] >> n & 1
                    yield (512 + (k & 15) * 16 + t if n > 3 else 768 + n), bit
                    t = t * 2 + bit

def encode(p, w, h, odds):
    lo, hi, out = 0, 0xFFFFFFFF, bytearray()
    for cell, yes in steps(p, w, h):
        mid = lo + ((hi - lo) >> 8) * odds[cell]
        if yes: hi = mid
        else: lo = mid + 1
        while (lo ^ hi) >> 24 == 0:
            out.append(hi >> 24); lo = lo << 8 & 0xFFFFFFFF; hi = (hi << 8 & 0xFFFFFFFF) | 255
    if w * h:                                                       # As few bytes as will do, whatever comes after them
        for n in (1, 2, 3, 4):
            s = 32 - 8 * n; v = ((lo + (1 << s) - 1) >> s) << s
            if v + (1 << s) - 1 <= hi: out += v.to_bytes(4, "big")[:n]; break
    return bytes(out)

def read(path):
    text = open(path, encoding="utf8", errors="replace").read()
    name, body = re.search(r"(\w+)\s*\[\w*\]\s*PROGMEM\s*=\s*\{(.*?)\}\s*;", text, re.S).groups()
    return name, bytes(int(x, 16) for x in re.findall(r"0[xX][0-9a-fA-F]+", re.sub(r"//.*", "", body)))

def pack(d):
    n, version = struct.unpack(">II", d[:8])
    assert version == 11, "not a font, or packed already"
    glyphs, o = [], 24 + 28 * n
    for i in range(n):
        h, w = struct.unpack(">II", d[28 + 28 * i:36 + 28 * i]); glyphs.append((w, h, d[o:o + w * h])); o += w * h
    count = [[1, 1] for _ in range(CELLS)]
    for w, h, p in glyphs:
        for cell, yes in steps(p, w, h): count[cell][yes] += 1
    odds = bytes(min(255, max(1, round(256 * y / (a + y)))) for a, y in count)
    head, data, crc = bytearray(d[:24 + 28 * n]), bytearray(), 0
    head[4:8] = struct.pack(">I", 12)
    base = len(head) + CELLS
    for i, (w, h, p) in enumerate(glyphs):
        head[48 + 28 * i:52 + 28 * i] = struct.pack(">I", base + len(data)); data += encode(p, w, h, odds); crc = zlib.crc32(p, crc)
    return bytes(head) + odds + bytes(data) + bytes(4), crc, max(w * h for w, h, _ in glyphs)

if __name__ == "__main__":
    name, d = read(sys.argv[1]); out, crc, big = pack(d)
    with open(sys.argv[2], "w", newline="\n") as f:
        f.write(f"#include <pgmspace.h>\n\n// Made by tools/pack_fonts.py, pixels crc32 {crc:08X}, largest {big}\nconst uint8_t {name}[] PROGMEM = {{\n")
        for i in range(0, len(out), 32): f.write("  " + "".join(f"0x{b:02X}," for b in out[i:i + 32]) + "\n")
        f.write("};\n")
    print(f"{name} {len(d)} -> {len(out)}, crc {crc:08X}, largest {big}")
