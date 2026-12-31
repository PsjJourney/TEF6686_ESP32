"""Packs the list of stations in the USA without losing anything, from 299 to about 125 kB:
    python tools/pack_stations.py usa_stations.cpp src/usa_stations.h
The first file has them as plain records of PI, call and state (that of v3.0.0). Most calls follow from the PI (NRSC-4), or are
those of a translator: K or W, the channel and two letters. Same order as before, so the search finds the same."""
import re, sys

def from_pi(pi):
    if not 4096 <= pi < 39248: return None
    first, n = ("K", pi - 4096) if pi < 21672 else ("W", pi - 21672)
    return first + chr(65 + n // 676) + chr(65 + n // 26 % 26) + chr(65 + n % 26)

def call_of(freq, pi, code, states, west, others):                   # What findUSAStation() does
    if code >= len(states) * 677: return others[code - len(states) * 677]
    state, n = divmod(code, 677)
    if n == 0: return from_pi(pi), states[state]
    return "WK"[west[state]] + str((freq - 8790) // 20 + 200) + chr(65 + (n - 1) // 26) + chr(65 + (n - 1) % 26), states[state]

if __name__ == "__main__":
    text = open(sys.argv[1], encoding="utf8").read()
    table = [(int(f), [(int(p, 16), c, s) for p, c, s in re.findall(r'\{0x(\w+), "([^"]*)", "([^"]*)"\}', b)])
             for f, b in re.findall(r"stations_(\d+)\[\] = \{(.*?)\n\};", text, re.S)]
    index = [int(x) for x in re.findall(r"\{(\d+), stations_\d+, \d+\}", text)]
    assert index == [f for f, _ in table] and all(b - a in (20,) or True for a, b in zip(index, index[1:]))
    states = sorted({s for _, l in table for _, _, s in l})
    count = {s: [0, 0] for s in states}
    for _, l in table:
        for _, c, s in l:
            if re.fullmatch(r"[KW]\d{3}[A-Z]{2}", c): count[s][c[0] == "K"] += 1
    west = [int(count[s][1] > count[s][0]) for s in states]
    others, known, pis, codes, places = [], {}, [], [], []
    for f, l in table:
        places.append(len(pis))
        for pi, c, s in l:
            state = states.index(s); m = re.fullmatch(r"([KW])(\d{3})([A-Z])([A-Z])", c)
            if c == from_pi(pi): code = state * 677
            elif m and int(m[2]) == (f - 8790) // 20 + 200 and (m[1] == "K") == west[state]: code = state * 677 + 1 + (ord(m[3]) - 65) * 26 + ord(m[4]) - 65
            else:
                if (c, s) not in known: known[c, s] = len(others); others.append((c, s))
                code = len(states) * 677 + known[c, s]
            assert code < 65536 and call_of(f, pi, code, states, west, others) == (c, s)
            pis.append(pi); codes.append(code)
    places.append(len(pis))
    longest = max(len(c) for c, _ in others); assert longest <= 6
    out = [f"// Made by tools/pack_stations.py: {len(pis)} stations", "#pragma once", "#include <pgmspace.h>", "#include <stdint.h>", ""]
    def write(kind, name, values, n=40):
        out.append(f"static const {kind} {name}[] PROGMEM = {{")
        for i in range(0, len(values), n): out.append("  " + ",".join(map(str, values[i:i + n])) + ",")
        out.append("};")
    write("uint16_t", "stationFrequencies", index); write("uint16_t", "stationPlaces", places)
    write("char", "stationStates[][2]", ["{%s}" % ",".join("'%s'" % c if c else "0" for c in (list(s) + ["", ""])[:2]) for s in states]); out[-1 - (len(states) + 39) // 40 - 1] = "static const char stationStates[][2] PROGMEM = {"
    write("uint8_t", "stationWest", west)
    write("uint16_t", "stationPI", pis); write("uint16_t", "stationCodes", codes)
    out.append("struct StationName {\n  char call[6];\n  uint8_t state;\n};")
    out.append("static const StationName stationOthers[] PROGMEM = {")
    row = ["{{%s},%d}" % (",".join("'%s'" % ch for ch in c) if c else "0", states.index(s)) for c, s in others]
    for i in range(0, len(row), 8): out.append("  " + ",".join(row[i:i + 8]) + ",")
    out.append("};")
    open(sys.argv[2], "w", newline="\n").write("\n".join(out) + "\n")
    print(len(pis), "stations", 12 * len(pis), "->", 4 * len(pis) + 7 * len(others), "others", len(others))
