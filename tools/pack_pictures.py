"""Packs the pictures of the menu without losing anything, from 557 to about 36 kB:
    python tools/pack_pictures.py menugraphics.h src/menugraphics.h
The first file has them as plain arrays of RGB565 (that of v3.0.0). Every row is a list of runs, equal rows are kept once."""
import re, sys, zlib

SIZE = {76800: 320, 49640: 292, 5776: 304, 4800: 150, 2100: 70}      # The width follows from the number of pixels

def pack(v, w):
    colours = sorted(set(v)); assert len(colours) <= 256
    place = {c: i for i, c in enumerate(colours)}
    rows, runs, known = [], bytearray(), {}
    for y in range(0, len(v), w):
        out, x = bytearray(), y
        while x < y + w:
            n = 1
            while x + n < y + w and n < 256 and v[x + n] == v[x]: n += 1
            out += bytes((n - 1, place[v[x]])); x += n
        out = bytes(out)
        if out not in known: known[out] = len(runs); runs += out
        rows.append(known[out])
    assert len(runs) < 65536
    return colours, rows, runs

def unpack(colours, rows, runs, w):
    v = []
    for at in rows:
        n = 0
        while n < w: v += [colours[runs[at + 1]]] * (runs[at] + 1); n += runs[at] + 1; at += 2
    return v

if __name__ == "__main__":
    text, total = open(sys.argv[1], encoding="utf8").read(), 0
    out = ["// Made by tools/pack_pictures.py", "#ifndef MENUGRAPHICS_H", "#define MENUGRAPHICS_H", '#include "tft_panel.h"', ""]
    def table(kind, name, values):
        out.append(f"static const {kind} {name}[] PROGMEM = {{")
        for i in range(0, len(values), 40): out.append("  " + ",".join(map(str, values[i:i + 40])) + ",")
        out.append("};")
    for own, name, body in re.findall(r"^(static )?const uint16_t (\w+)\[\][^{]*\{(.*?)\};", text, re.S | re.M):
        v = [int(x, 16) for x in re.findall(r"0x([0-9a-fA-F]+)", body)]; w = SIZE[len(v)]
        colours, rows, runs = pack(v, w)
        assert unpack(colours, rows, runs, w) == v
        table("uint16_t", name + "_colours", colours); table("uint16_t", name + "_rows", rows); table("uint8_t", name + "_runs", list(runs))
        crc = zlib.crc32(b"".join(x.to_bytes(2, "big") for x in v))
        out.append(f"{own}extern const PackedPicture {name};" if not own else ""); out[-1] = out[-1].strip()
        out.append(f"{own}const PackedPicture {name} PROGMEM = {{{w}, {len(v) // w}, {name}_colours, {name}_rows, {name}_runs}};   // crc32 {crc:08X}\n")
        size = 2 * len(colours) + 2 * len(rows) + len(runs); total += size
        print(f"{name} {2 * len(v)} -> {size}, crc {crc:08X}")
    open(sys.argv[2], "w", newline="\n").write("\n".join(out) + "#endif\n"); print("all", total)
