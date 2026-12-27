# -*- coding: utf-8 -*-
"""Generate src/webremote_stations.h from the Jiangsu FM station list text."""
import re
import pathlib

ROOT = pathlib.Path(__file__).resolve().parent.parent
SRC = ROOT / "tools" / "js_stations_raw.txt"
DST = ROOT / "src" / "webremote_stations.h"

CITIES = [
    "\u5357\u4eac", "\u65e0\u9521", "\u5f90\u5dde", "\u5e38\u5dde", "\u82cf\u5dde",
    "\u5357\u901a", "\u8fde\u4e91\u6e2f", "\u6dee\u5b89", "\u76d0\u57ce", "\u626c\u5dde",
    "\u9547\u6c5f", "\u6cf0\u5dde", "\u5bbf\u8fc1",
]

def main():
    text = SRC.read_text(encoding="utf-8").strip()
    alt = "|".join(CITIES)
    pat = re.compile(r"(\d+)(" + alt + r")市(.+?)(\d+(?:\.\d+)?)(.+?)(?=\d+(?:" + alt + r")市|$)")
    rows = []
    for m in pat.finditer(text):
        idx = int(m.group(1))
        city = CITIES.index(m.group(2)) + 1
        where, freq, name = m.group(3), m.group(4), m.group(5).strip()
        f10 = int(round(float(freq) * 10))
        if not (870 <= f10 <= 1080):
            raise ValueError((idx, freq))
        if idx != len(rows) + 1:
            raise ValueError(("index", idx, len(rows)))
        rows.append((f10, city, where, name))
    print("parsed rows:", len(rows))
    if len(rows) != 282:
        raise ValueError("expected 282 rows")

    def quote(s):
        return '"' + s.replace("\\", "\\\\").replace('"', '\\"') + '"'

    out = [
        "#ifndef WEBREMOTE_STATIONS_H",
        "#define WEBREMOTE_STATIONS_H",
        "",
        "// Jiangsu Provincial Radio and Television Bureau: FM stations in broadcast (282 entries).",
        "// Source: https://jsgd.jiangsu.gov.cn/col/col90856/index.html",
        "// f10 = frequency in 0.1 MHz, city = 1..13, where = district, name = programme.",
        "struct RemoteStation {",
        "  uint16_t f10;",
        "  uint8_t city;",
        "  const char *where;",
        "  const char *name;",
        "};",
        "",
        "static const char *const REMOTE_STATION_CITIES[13] PROGMEM = {",
        "  " + ", ".join(quote(c) for c in CITIES),
        "};",
        "",
        "#define REMOTE_STATIONS_COUNT 282",
        "static const RemoteStation REMOTE_STATIONS[REMOTE_STATIONS_COUNT] PROGMEM = {",
    ]
    for f10, city, where, name in rows:
        out.append("  {%d, %d, %s, %s}," % (f10, city, quote(where), quote(name)))
    out += ["};", "", "#endif"]
    DST.write_text("\n".join(out) + "\n", encoding="utf-8")
    print("wrote", DST, "bytes:", len("\n".join(out).encode("utf-8")))
    print("sample:", rows[0], rows[100], rows[-1])

if __name__ == "__main__":
    main()
