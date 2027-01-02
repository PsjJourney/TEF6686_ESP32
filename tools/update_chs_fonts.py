#!/usr/bin/env python3
"""Check Chinese UI font coverage, or append missing glyphs without changing existing ones.

Check (standard library only): python3 tools/update_chs_fonts.py
Update: python3 tools/update_chs_fonts.py --font /path/to/NotoSansCJKsc-Regular.otf
Updating requires Pillow and fonttools. Use the SIL OFL font covered by
docs/Noto-CJK-LICENSE.txt; the original font header and glyphs are preserved.
"""

import argparse
import ast
import json
from pathlib import Path
import re
import struct
from pack_fonts import unpack_vlw, pack, header

ROOT = Path(__file__).resolve().parents[1]


def ui_characters():
    source = (ROOT / "src/language.h").read_text()
    block = re.search(r'\{\s*"Simplified Chinese".*?\n\s*\},', source, re.S)
    if not block:
        raise ValueError("Simplified Chinese language block not found")
    strings = re.findall(r'"(?:\\.|[^"\\])*"', block.group())
    return {ord(c) for s in strings for c in ast.literal_eval(s) if ord(c) > 32}


def station_characters():
    db = json.loads((ROOT / 'data/stations/jiangzhehu.json').read_text())
    return {ord(c) for r in db['stations'] for c in r['name'] if ord(c) > 32} | {ord('，')}


def read_font(path):
    text = path.read_text()
    tokens = list(re.finditer(r"0x[0-9A-Fa-f]{2}\b", text))
    data = bytes(int(t.group(), 16) for t in tokens)
    if data[4:8] != b'\0\0\0\x0b':
        size = int(re.search(r'FONT(\d+)', path.name).group(1))
        data = unpack_vlw(data, size)
        text = header(path.stem, data)
        tokens = list(re.finditer(r"0x[0-9A-Fa-f]{2}\b", text))
    count, version, size, _, _, _ = struct.unpack_from(">6I", data)
    if version != 11 or not count:
        raise ValueError(f"Unsupported font header: {path}")
    rows = [struct.unpack_from(">7i", data, 24 + i * 28) for i in range(count)]
    end = 24 + count * 28
    glyphs = {}
    for row in rows:
        code, height, width, advance, dy, dx, _ = row
        if code in glyphs or not (0 <= code <= 0xFFFF):
            raise ValueError(f"Duplicate or invalid Unicode glyph: {path}")
        if not (0 < height <= 255 and 0 < width <= 255 and 0 < advance <= 255
                and -32768 <= dy <= 32767 and -128 <= dx <= 127):
            raise ValueError(f"Invalid glyph metrics: {path}")
        bitmap = data[end:end + height * width]
        if len(bitmap) != height * width or not any(bitmap):
            raise ValueError(f"Missing or empty bitmap U+{code:04X}: {path}")
        glyphs[code] = (row, bitmap)
        end += height * width
    return text, tokens, data, size, glyphs, end


def append_missing(path, font_path, missing):
    from PIL import ImageFont
    from fontTools.ttLib import TTFont

    packed = 'alignas(4)' in path.read_text()
    text, tokens, data, size, original, bitmap_end = read_font(path)
    with TTFont(font_path) as source:
        unsupported = missing - source.getBestCmap().keys()
    if unsupported:
        raise ValueError("Source font lacks: " + "".join(map(chr, sorted(unsupported))))
    font = ImageFont.truetype(str(font_path), size)
    records, bitmaps = bytearray(), bytearray()
    for code in sorted(missing):
        mask, (dx, top) = font.getmask2(chr(code), mode="L", anchor="ls")
        width, height = mask.size
        advance = round(font.getlength(chr(code)))
        if not width or not height or not any(bytes(mask)):
            raise ValueError(f"Source font rendered an empty glyph: U+{code:04X}")
        records.extend(struct.pack(">7i", code, height, width, advance, -top, dx, 0))
        bitmaps.extend(bytes(mask))

    def insertion(offset, added):
        lines = ["  " + " ".join(f"0x{v:02X}," for v in added[i:i + 16])
                 for i in range(0, len(added), 16)]
        pos = tokens[offset].start()
        start = pos
        while start and text[start - 1].isspace():
            start -= 1
        return start, pos, "\n" + "\n".join(lines) + "\n  "

    # Insert at byte boundaries to keep the large existing bitmap arrays' formatting.
    edits = [insertion(24 + len(original) * 28, records),
             insertion(bitmap_end, bitmaps)]
    count = struct.pack(">I", len(original) + len(missing))
    edits += [(tokens[i].start(), tokens[i].end(), f"0x{value:02X}")
              for i, value in enumerate(count)]
    for start, end, replacement in sorted(edits, reverse=True):
        text = text[:start] + replacement + text[end:]
    if packed:
        raw = bytes(int(x, 16) for x in re.findall(r'0x([0-9A-Fa-f]{2})\b', text))
        encoded, crc, largest = pack(raw)
        text = header(path.stem, encoded, f'// Packed pixels crc32 {crc:08X}, largest {largest}')
    path.write_text(text)
    _, _, updated_data, _, updated, updated_end = read_font(path)
    if (any(updated[code] != glyph for code, glyph in original.items())
            or updated_data[updated_end:] != data[bitmap_end:]):
        raise ValueError("Existing font data changed")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--font", type=Path, help="Append missing glyphs from Noto Sans CJK SC")
    args = parser.parse_args()
    failed = False
    for size in (16, 28):
        required = ui_characters() | (station_characters() if size == 16 else set())
        path = ROOT / f"src/FONT{size}_CHS.h"
        glyphs = read_font(path)[4]
        missing = required - glyphs.keys()
        if missing and args.font:
            append_missing(path, args.font, missing)
            print(f"{path.name}: added {''.join(map(chr, sorted(missing)))}")
            missing = required - read_font(path)[4].keys()
        if missing:
            print(f"{path.name}: missing {''.join(map(chr, sorted(missing)))}")
            failed = True
        else:
            print(f"{path.name}: all {len(required)} required UI/station characters covered")
    return int(failed)


if __name__ == "__main__":
    raise SystemExit(main())
