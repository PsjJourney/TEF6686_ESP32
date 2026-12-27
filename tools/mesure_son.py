"""Mesure ce que la puce TEF peut sortir par l'I2C. Lit seulement, sauf 16 mots dans une zone libre.

    python tools/mesure_son.py COM5          sur la radio (firmware avec bridge.cpp)
    python tools/mesure_son.py --simulation  verifie l'outil sans radio
"""
import json
import re
import struct
import sys
import time

MEM = 0x2000          # mots de memoire de donnees lus
FREE = 0x1ED0         # zone des echantillons MPX, libre hors de la vue du spectre
PATTERN = [0x5A01, 0xC3F2, 0x17E3, 0x9BD4] + [0xA500 + i for i in range(12)]
SOUND = {102: (0x0751, 0x08F9), 205: (0x18FC, 0x18AD)}   # pointeurs du son, cellules G et D
NEED = {"16 bits mono 32 kHz": 63.3, "8 bits mono 42 kHz": 42.2}   # ko/s


class Radio:
    def __init__(self, port):
        import serial
        for baud in (115200, 19200):
            self.s = serial.Serial()
            self.s.port, self.s.baudrate, self.s.timeout = port, baud, 1
            self.s.dtr = self.s.rts = False          # sinon l'ESP32 redemarre
            self.s.open()
            end = time.time() + 12
            while time.time() < end:
                self.s.reset_input_buffer()
                self.s.write(b"~\n")
                hello = self.s.readline().decode("ascii", "replace")
                if hello.startswith("bridge"):
                    self.hello = hello.strip()
                    return
            self.s.close()
        raise SystemExit("La radio ne repond pas : mauvais port, ou firmware sans la mesure.")

    def ask(self, line, timeout=20):
        self.s.timeout = timeout
        self.s.write(line.encode() + b"\n")
        return self.s.readline().decode("ascii", "replace").strip()

    def close(self):
        self.ask("q")
        self.s.close()


class Simulation:
    """Une puce V102 dont le tampon de reponse est en 0x0340 et se lit sur 32 mots."""
    BUF = 0x0340

    def __init__(self):
        self.hello, self.x, self.t = "bridge 1 TEF102 model 0903 heap 100000", [(i * 40503) & 0xFFFF for i in range(MEM)], 0
        self.x[0x0751], self.x[0x0752] = 0x08F9, 0x08FA

    def _read(self, cmd, n):
        if cmd[:2] == b"\xfa\x81":
            a = cmd[5] << 8 | cmd[6]
            self.x[self.BUF:self.BUF + 4] = [self.x[(a + i) % MEM] for i in range(4)]
        self.t += 1
        self.x[0x08F9], self.x[0x08FA] = self.t * 77 & 0xFFFF, self.t * 91 & 0xFFFF
        return struct.pack(">32H", *self.x[self.BUF:self.BUF + 32])[:n]

    def ask(self, line, timeout=0):
        k, a = line[0], line[1:].split(",")
        if k == "w":
            c = bytes.fromhex(a[0])
            self.x[c[5] << 8 | c[6]] = c[7] << 8 | c[8]
            return "ok"
        if k == "r":
            return self._read(bytes.fromhex(a[0]), int(a[1])).hex().upper()
        if k == "d":
            s, n = int(a[0], 16), int(a[1], 16)
            return b"".join(self._read(bytes((0xFA, 0x81, 1, 0, 16, i >> 8, i & 255)), 8) for i in range(s, s + n, 4)).hex().upper()
        if k == "b":
            return f"{int(a[2]) * (60 + (9 + int(a[1])) * 9)} 0 0"
        return "ok"

    def close(self):
        pass


def words(text):
    if not re.fullmatch(r"([0-9A-F]{4})+", text or ""):
        raise SystemExit(f"Reponse illisible : {text[:80]!r}")
    return [int(text[i:i + 4], 16) for i in range(0, len(text), 4)]


def measure(r):
    tef = int(re.search(r"TEF(\d+)", r.hello)[1])
    if tef not in SOUND:
        raise SystemExit(f"Version de puce {tef} non geree.")
    sub = 0x10 if tef == 102 else 0
    read = lambda a: f"FA810100{sub:02X}{a:04X}"
    out = {"radio": r.hello, "debit": {}}

    for i, v in enumerate(PATTERN):
        r.ask(f"wFA02010000{FREE + i:04X}{v:04X}")

    for clock in (400000, 1000000):
        if r.ask(f"c{clock}") != "ok":
            continue
        for n in (8, 14, 32, 64):
            us, failed, different = map(int, r.ask(f"b{read(FREE)},{n},  2000").split())
            out["debit"][f"{clock // 1000}k/{n}"] = {"ko_s": round(2000 * n / us * 1000, 1), "echecs": failed, "differents": different}
    r.ask("c400000")

    # Au-dela des 8 octets de la reponse, la puce envoie-t-elle la suite de son tampon ?
    long = words(r.ask(f"r{read(FREE)},64"))
    out["reponse_64"] = [f"{w:04X}" for w in long]
    out["motif_ok"] = long[:4] == PATTERN[:4]

    # Ou est ce tampon ? Le motif y reste apres une lecture ; lu mot a mot, seul le premier mot change.
    r.ask(f"r{read(FREE)},8")
    dump = words(r.ask(f"d0,{MEM:X}", 60))
    tail = long[4:12]
    out["tampon"] = [f"{a - 4:04X}" for a in range(4, MEM - 8) if len(set(tail)) > 2 and dump[a:a + 8] == tail]

    pointer, cells = SOUND[tef]
    out["pointeurs_son"] = [f"{w:04X}" for w in dump[pointer:pointer + 2]]
    left = [words(r.ask(f"r{read(cells)},8"))[0] for _ in range(100)]
    out["son_valeurs_distinctes"] = len(set(left))
    return out, dump


def verdict(out):
    best = {n: v["ko_s"] for n in (8, 14, 32, 64) if (v := out["debit"].get(f"1000k/{n}")) and not v["echecs"]}
    text = [f"Puce : {out['radio']}", f"Debits a 1 MHz (ko/s) par taille de reponse : {best}"]
    text.append(f"Tampon de reponse trouve en : {', '.join(out['tampon']) or 'introuvable'}")
    text.append(f"Son lisible : {'oui' if out['son_valeurs_distinctes'] > 10 else 'non'}")
    for name, need in NEED.items():
        # 15 % du bus reste au RDS et a l'affichage
        ok = [n for n, k in best.items() if k * 0.85 >= need and (n == 8 or out["tampon"])]
        text.append(f"{name} ({need} ko/s) : " + (f"possible avec {min(ok)} octets" if ok else "pas possible"))
    return "\n".join(text)


if __name__ == "__main__":
    if len(sys.argv) != 2:
        raise SystemExit(__doc__)
    simulated = sys.argv[1] == "--simulation"
    radio = Simulation() if simulated else Radio(sys.argv[1])
    try:
        result, memory = measure(radio)
    finally:
        radio.close()
    print(verdict(result))
    if simulated:
        assert result["motif_ok"] and result["tampon"] == ["0340"] and result["son_valeurs_distinctes"] > 10, result
        print("Simulation : OK")
    else:
        with open("mesure_son.json", "w") as f:
            json.dump({**result, "memoire": [f"{w:04X}" for w in memory]}, f, indent=1)
        print("Details dans mesure_son.json")
