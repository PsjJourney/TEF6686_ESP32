"""Makes src/language_table.h from src/language.h: run this after a change of the texts.
Every language has pairs of its own: a byte that the texts do not use stands for two others, over and over. textUI() takes them apart again."""
import collections, os, re
here = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "src")
source = open(os.path.join(here, "language.h"), encoding="utf8").read()
body = source[source.index("myLanguage["):]
count, texts = (int(x) for x in re.match(r"myLanguage\[(\d+)\]\[(\d+)\]", body).groups())
rows, row, text = [], None, None
for t in re.finditer(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\])*"|[{},;]', body[body.index("=") + 1:], re.S):
    t = t[0]
    if t[0] == "/": continue
    if t[0] == '"':
        part = re.sub(rb"\\(x[0-9a-fA-F]{1,2}|[0-7]{1,3}|.)", lambda m: {b"n": b"\n", b'"': b'"', b"\\": b"\\", b"t": b"\t"}.get(m[1]) or bytes([int(m[1][1:], 16) if m[1][:1] == b"x" else int(m[1], 8)]), t[1:-1].encode())
        text = (text or b"") + part
        continue
    if text is not None: row.append(text); text = None
    if t == "{": row = []
    elif t == "}" and row: rows.append(row); row = []
    elif t == ";": break
assert len(rows) == count and all(len(r) == texts for r in rows), [len(r) for r in rows]

def pack(row):
    free = [b for b in range(1, 256) if b not in set(b"".join(row))]
    row, pairs = [list(t) for t in row], {}
    for code in free:
        n = collections.Counter(p for t in row for p in zip(t, t[1:]))
        if not n: break
        pair, often = n.most_common(1)[0]
        if often < 4: break
        pairs[code] = pair
        for t in row:
            i = 0
            while i + 1 < len(t):
                if (t[i], t[i + 1]) == pair: t[i:i + 2] = [code]
                i += 1
    def depth(b): return 1 + max(map(depth, pairs[b])) if b in pairs else 0
    assert max(map(depth, pairs)) < 32                                # What textUI() has room for
    return [bytes(t) for t in row], pairs

def unpack(t, pairs): return b"".join(unpack(pairs[b], pairs) if b in pairs else bytes([b]) for b in t)

data, starts, dictionary = b"", [], []
for row in rows:
    packed, pairs = pack(row)
    assert [unpack(t, pairs) for t in packed] == row
    first = len(data)
    for i, t in enumerate(packed):
        if i % 8 == 0: starts.append(len(data))
        data += t + b"\0"
    dictionary.append([p for c in range(256) for p in pairs.get(c, (0, 0))])
longest = max(len(t) for r in rows for t in r)
def lines(values, n=32): return ",\n  ".join(",".join(map(str, values[i:i + n])) for i in range(0, len(values), n))
open(os.path.join(here, "language_table.h"), "w", encoding="utf8", newline="\n").write(f"""// Made by tools/pack_language.py from language.h: change the texts there
static const uint8_t LANGUAGES = {count};
static const uint16_t TEXTS = {texts}, LONGEST_TEXT = {longest};
static const uint8_t textPairs[LANGUAGES][256][2] = {{
  {lines([x for d in dictionary for x in d])}
}};
static const uint32_t textStarts[LANGUAGES * ((TEXTS + 7) / 8)] = {{                      // Of every eighth
  {lines(starts, 16)}
}};
static const uint8_t textData[] = {{
  {lines(data)}
}};
""")
print(f"{sum(len(t) + 1 for r in rows for t in r) + 4 * count * texts} -> {len(data) + 512 * count + 4 * len(starts)} bytes, longest {longest}")
