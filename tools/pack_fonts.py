"""Packs a smooth font of TFT_eSPI (.vlw as a C array) without losing anything, to less than half its size:
    python tools/pack_fonts.py FONT28.h src/FONT28.h
The file may hold several fonts. The pixels are coded one by one from their neighbours, see UnpackGlyph() in src/tft_panel.cpp;
those of large characters (more than ROOM pixels) stay as they are. The sizes come as the tables that the library makes of them,
so it uses them where they are and needs no memory for a font:
    count, ascent, descent, largest descent, packed, 0 (16 bits each), then for every character
    where its pixels are (32 bits), code, dY (16 bits), height, width, advance, dX (8 bits), then the odds (packed) and the pixels"""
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

ROOM = 1024                                                         # GLYPH_ROOM in src/tft_panel.cpp

def read(path):
    text = open(path, encoding="utf8", errors="replace").read()
    for name, note, body in re.findall(r"(\w+)\s*\[\w*\]\s*PROGMEM\s*=\s*\{([^\n]*)\n(.*?)\}\s*;", text, re.S):
        yield name, note.strip(), bytes(int(x, 16) for x in re.findall(r"0[xX][0-9a-fA-F]+", re.sub(r"//.*", "", body)))

def pixels(d):
    """Of every character, from the plain font or from one packed the former way (version 12)"""
    n, version = struct.unpack(">II", d[:8]); assert version in (11, 12), "not a font, or packed already"
    o, odds = 24 + 28 * n, d[24 + 28 * n:24 + 28 * n + CELLS]
    for i in range(n):
        h, w, _, _, _, at = struct.unpack(">6I", d[28 + 28 * i:52 + 28 * i])
        if version == 11: yield w, h, d[o:o + w * h]; o += w * h
        else: yield w, h, decode(d, at, w, h, odds)

def decode(d, at, w, h, odds):
    lo, hi, now, p = 0, 0xFFFFFFFF, int.from_bytes(d[at:at + 4], "big"), bytearray(w * h); at += 4
    def ask(cell):
        nonlocal lo, hi, now, at
        mid = lo + ((hi - lo) >> 8) * odds[cell]; yes = now <= mid
        if yes: hi = mid
        else: lo = mid + 1
        while (lo ^ hi) >> 24 == 0:
            lo = lo << 8 & 0xFFFFFFFF; hi = (hi << 8 & 0xFFFFFFFF) | 255; now = (now << 8 & 0xFFFFFFFF) | (d[at] if at < len(d) else 0); at += 1
        return yes
    for i in range(w * h):
        x, y = i % w, i // w
        k = (kind(p[i - 1]) if x else 0) | (kind(p[i - w]) if y else 0) << 2 | (kind(p[i - w - 1]) if x and y else 0) << 4 | (kind(p[i - w + 1]) if y and x + 1 < w else 0) << 6
        if ask(k): continue
        if ask(256 + k): p[i] = 255; continue
        t = 1
        for n in range(7, -1, -1): t = t * 2 + ask(512 + (k & 15) * 16 + t if n > 3 else 768 + n)
        p[i] = t & 255
    return bytes(p)

def pack(d):
    n = struct.unpack(">I", d[:4])[0]; ascent, descent = struct.unpack(">II", d[16:24])
    glyphs = list(pixels(d)); big = max(w * h for w, h, _ in glyphs); packed = big <= ROOM
    codes, dys, dxs, advance, deepest = [], [], [], [], descent
    for i, (w, h, _) in enumerate(glyphs):
        code, _, _, a, dy, dx = struct.unpack(">IIIIii", d[24 + 28 * i:48 + 28 * i])
        codes.append(code & 0xFFFF); dys.append(dy); dxs.append(dx); advance.append(a & 255)
        if h - dy > deepest and (0x20 < code < 0xA0 and code != 0x7F or code > 0xFF): deepest = h - dy     # As TFT_eSPI::loadMetrics() does it
    odds = b""
    if packed:
        count = [[1, 1] for _ in range(CELLS)]
        for w, h, p in glyphs:
            for cell, yes in steps(p, w, h): count[cell][yes] += 1
        odds = bytes(min(255, max(1, round(256 * y / (a + y)))) for a, y in count)
    base, data, places, crc = 12 + 12 * n + len(odds), bytearray(), [], 0
    for w, h, p in glyphs:
        places.append(base + len(data)); crc = zlib.crc32(p, crc)
        part = encode(p, w, h, odds) if packed else p
        if packed: assert decode(part, 0, w, h, odds) == p
        data += part
    out = struct.pack("<6H", n, ascent, descent, deepest, packed, 0) + struct.pack(f"<{n}I", *places) + struct.pack(f"<{n}H", *codes) + struct.pack(f"<{n}h", *dys)
    out += bytes(h for _, h, _ in glyphs) + bytes(w for w, _, _ in glyphs) + bytes(advance) + struct.pack(f"<{n}b", *dxs)
    assert len(out) + len(odds) == base
    return out + odds + bytes(data) + bytes(4 * packed), crc, big

def unpack_vlw(data, size):
    """Recover glyph records/pixels from the Flash format for the font editor."""
    n, ascent, descent, deepest, packed, reserved = struct.unpack_from('<6H', data)
    if not n or packed not in (0, 1) or reserved or len(data) < 12 + 12 * n + packed * CELLS:
        raise ValueError('Invalid packed font header')
    places = struct.unpack_from(f'<{n}I', data, 12)
    codes = struct.unpack_from(f'<{n}H', data, 12 + 4 * n)
    dys = struct.unpack_from(f'<{n}h', data, 12 + 6 * n)
    heights = data[12 + 8*n:12 + 9*n]
    widths = data[12 + 9*n:12 + 10*n]
    advances = data[12 + 10*n:12 + 11*n]
    dxs = struct.unpack_from(f'<{n}b', data, 12 + 11*n)
    odds = data[12 + 12*n:12 + 12*n + CELLS]
    rows, bitmap = bytearray(), bytearray()
    for i, at in enumerate(places):
        w, h = widths[i], heights[i]
        if at < 12 + 12*n + packed * CELLS or at > len(data) or (packed and w*h > ROOM):
            raise ValueError('Invalid packed glyph')
        p = decode(data, at, w, h, odds) if packed else data[at:at+w*h]
        if len(p) != w*h:
            raise ValueError('Truncated glyph')
        rows += struct.pack('>7i', codes[i], h, w, advances[i], dys[i], dxs[i], 0)
        bitmap += p
    return struct.pack('>6I', n, 11, size, 0, ascent, descent) + rows + bitmap + bytes(4)

def header(name, data, note=''):
    lines = ['#include <pgmspace.h>', '', note,
             f'alignas(4) const uint8_t {name}[] PROGMEM = {{']
    lines += ['  ' + ''.join(f'0x{v:02X},' for v in data[i:i+32]) for i in range(0, len(data), 32)]
    return '\n'.join(lines + ['};', ''])

if __name__ == "__main__":
    text = "#include <pgmspace.h>\n"
    for name, note, d in read(sys.argv[1]):
        out, crc, big = pack(d)
        text += f"\n// Made by tools/pack_fonts.py, pixels crc32 {crc:08X}, largest {big}{'. ' + note[2:].strip() if note.startswith('//') else ''}\nalignas(4) const uint8_t {name}[] PROGMEM = {{\n"
        for i in range(0, len(out), 32): text += "  " + "".join(f"0x{b:02X}," for b in out[i:i + 32]) + "\n"
        text += "};\n"
        print(f"{name} {len(d)} -> {len(out)}, crc {crc:08X}, largest {big}")
    open(sys.argv[2], "w", newline="\n").write(text)
