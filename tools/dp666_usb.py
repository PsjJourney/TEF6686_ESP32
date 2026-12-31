"""Un seul cable USB : RDS et commandes d'un cote, son de l'autre. Menu Audio -> Audio USB : Marche.

    python tools/dp666_usb.py COM11                      son sur la sortie Windows par defaut
    python tools/dp666_usb.py COM11 --son "Line 2"       son vers cette sortie (cable virtuel pour fm-dx-webserver)
    python tools/dp666_usb.py COM11 --son non            pas de sortie Windows
    python tools/dp666_usb.py sorties                    liste les sorties
    python tools/dp666_usb.py test                       verifie le programme, sans radio

XDR-GTK et fm-dx-webserver, en meme temps : adresse 127.0.0.1, port 7373, mot de passe de --mdp (vide sinon).
Le son est aussi sur http://127.0.0.1:8000/ (WAV 48 kHz, 16 bits, stereo). --reseau : ouvert aux autres appareils.
"""
import argparse
import hashlib
import hmac
import queue
import random
import secrets
import socket
import string
import sys
import threading
import time

import numpy as np

FRAME, BLOCKS = 77, 4                       # F5 5F, vitesse, numero, 4 blocs de 18 octets, somme
RATES = (42187.5, 40625.0)
OUT = 48000


def checksum(data):
    total = 0
    for b in data:
        total = (total * 3 + b) & 255
    return total


class Splitter:
    """Octets du port serie -> lignes de texte et trames de son."""

    def __init__(self):
        self.data, self.line, self.bad = bytearray(), bytearray(), 0

    def feed(self, data):
        self.data += data
        lines, frames = [], []
        while self.data:
            at = self.data.find(b"\xF5")
            text = self.data if at < 0 else self.data[:at]
            for part in text.splitlines(True):
                self.line += part
                if self.line.endswith(b"\n"):
                    lines.append(bytes(self.line))
                    self.line.clear()
            del self.data[:len(text)]
            if at < 0 or len(self.data) < FRAME:
                break
            frame = bytes(self.data[:FRAME])
            if frame[1] == 0x5F and checksum(frame[2:-1]) == frame[-1]:
                frames.append(frame)
                del self.data[:FRAME]
            else:                                   # Octet perdu : on repart juste apres
                self.bad += 1
                del self.data[:1]
        return lines, frames


class InOrder:
    """L'adaptateur USB perd parfois quelques trames : on les redemande, la radio repart de la premiere qui manque."""

    def __init__(self, ask):
        self.ask, self.next, self.since, self.asked, self.lost = ask, None, None, 0, 0

    def run(self, frames, now):
        good = []
        for f in frames:
            if self.next is not None and 0 < (self.next - f[3]) & 255 < 128:
                continue                                # Deja eue : renvoyee trop tard
            if self.next is not None and f[3] != self.next:
                if self.since is None:
                    self.since, self.asked = now, self.asked + 1
                    self.ask(b"~R%d\n" % self.next)
                if now - self.since < 0.07:             # La radio en garde 97 ms, le tampon du PC 120 ms
                    continue
                self.lost += (f[3] - self.next) & 255
            self.next, self.since = (f[3] + 1) & 255, None
            good.append(f)
        return good


def decode(blocks, nine=False, was=None):
    """Blocs de 18 octets -> echantillons stereo. nine : FM en 9 bits, des differences, voir src/audio_patch.h ; was garde la fin du bloc d'avant."""
    if nine:
        was, out = [0, 0] if was is None else was, []
        for at in range(0, len(blocks), 18):
            b = blocks[at:at + 18]
            low, half = b[16] << 8 | b[17], b[1] >> 7
            step = [64 >> (6 - min(b[1] >> 4 & 7, 6)), 64 >> (6 - min(b[1] & 7, 6))]
            for i in range(14):
                c = i & 1
                value = ((b[2 + i] ^ 128) - 128) * 4 + (low >> 13 - i & 1) * 2 + half
                was[c] = max(-32768, min(32767, (was[c] * 15 >> 4) + value * step[c]))
                out.append(was[c])
        return np.array(out, float).reshape(-1, 2)
    d = np.frombuffer(blocks, np.uint8).reshape(-1, 18)
    scale = np.stack([d[:, 1] >> 4 & 7, d[:, 1] & 7], 1)
    fm = d[:, 2:].astype(np.int8).reshape(-1, 8, 2) * 256.0 / (1 << scale)[:, None, :]
    am = d[:, 2:].copy().view(">i2").astype(float)[:, :, None]       # AM : mono, 16 bits
    return np.where((d[:, 1] == 0x88)[:, None, None], am, fm).reshape(-1, 2)


class Repair:
    """Blocs perdus : une ligne droite a leur place, pour que le temps reste juste."""

    def __init__(self):
        self.number, self.end, self.lost, self.was = None, None, 0, [0, 0]

    def run(self, blocks, nine=False):
        parts = []
        for i in range(0, len(blocks), 18):
            x = decode(blocks[i:i + 18], nine, self.was)
            gap = 0 if self.number is None else (blocks[i] - self.number - 1) & 255
            if 0 < gap < 128:
                self.lost += gap
                parts.append(self.end + (x[0] - self.end) * (np.arange(1, gap * len(x) + 1) / (gap * len(x) + 1))[:, None])
            parts.append(x)
            self.number, self.end = blocks[i], x[-1]
        return np.vstack(parts)


class Resampler:
    TAPS, PHASES = 32, 1024

    def __init__(self):
        t = np.arange(self.TAPS) - self.TAPS / 2 + 1 - np.arange(self.PHASES)[:, None] / self.PHASES
        w = 0.92 * np.sinc(0.92 * t) * np.i0(8 * np.sqrt(np.clip(1 - (t / (self.TAPS / 2)) ** 2, 0, 1)))
        self.table = w / w.sum(1, keepdims=True)
        self.past, self.position = np.zeros((self.TAPS, 2)), 0.0

    def run(self, x, rate):
        x = np.vstack([self.past, x])
        n = max(0, int(np.ceil((len(x) - self.TAPS - self.position) / (rate / OUT))))
        at = self.position + np.arange(n) * (rate / OUT)
        whole = at.astype(int)
        phase = ((at - whole) * self.PHASES).astype(int)
        y = np.einsum("nkc,nk->nc", x[whole[:, None] + np.arange(self.TAPS)], self.table[phase])
        used = min(len(x) - self.TAPS, int(self.position + n * rate / OUT))
        self.position += n * rate / OUT - used
        self.past = x[used:]
        return np.clip(np.round(y), -32768, 32767).astype("<i2")


class Hub:
    def __init__(self, options):
        self.o, self.clients, self.listeners = options, [], []
        self.lock, self.port, self.out = threading.Lock(), None, None
        self.buffer, self.filled = bytearray(), False
        self.stats = {"lignes RDS": 0, "blocs": 0, "trames perdues": 0, "abimees": 0, "coupures": 0}

    def send(self, data):
        with self.lock:
            if self.port:
                self.port.write(data)

    # ---- son
    def play(self, out, frames, info, status):
        """Appele par la carte son."""
        n = frames * 4
        with self.lock:
            if not self.filled and len(self.buffer) >= OUT * 4 // 10:
                self.filled = True
            if self.filled and len(self.buffer) >= n:
                out[:] = bytes(self.buffer[:n])
                del self.buffer[:n]
                return
            if self.filled:
                self.stats["coupures"] += 1
            self.filled = False
        out[:] = bytes(n)

    def open_output(self):
        if self.o.son == "non":
            return
        import sounddevice as sd
        device = None if not self.o.son else next((i for i, d in enumerate(sd.query_devices()) if d["max_output_channels"] >= 2 and
                                                  self.o.son.lower() in d["name"].lower()), -1)
        if device == -1:
            raise SystemExit(f"Sortie introuvable : {self.o.son}. Liste : python tools/dp666_usb.py sorties")
        self.out = sd.RawOutputStream(samplerate=OUT, channels=2, dtype="int16", device=device, callback=self.play)
        self.out.start()

    def sound(self, y):
        data = y.tobytes()
        with self.lock:
            if self.out:
                self.buffer += data
                if len(self.buffer) > OUT * 4 // 2:         # Une demi-seconde de retard : on rattrape
                    del self.buffer[:len(self.buffer) - OUT * 4 // 8 // 4 * 4]
        for q in list(self.listeners):
            try:
                q.put_nowait(data)
            except queue.Full:
                pass

    # ---- port serie
    def connect(self, baud):
        import serial
        port = serial.Serial()
        port.port, port.baudrate, port.timeout, port.dtr, port.rts = self.o.com, 115200, 0.02, False, False
        try:
            port.open()
            # Optional Windows API; macOS/Linux use the driver's default buffers.
            set_buffer_size = getattr(port, "set_buffer_size", None)
            if callable(set_buffer_size):
                set_buffer_size(rx_size=65536)
            port.reset_input_buffer()
            port.write(b"\n~A%d\n" % baud)
            answer, end = b"", time.time() + 2
            while time.time() < end and b"~A\n" not in answer and b"~N\n" not in answer:
                answer += port.read(256)
            sound = b"~A\n" in answer
            if sound:
                port.baudrate = baud
            elif b"~N\n" in answer:
                print("Le son est eteint dans la radio : menu Audio -> Audio USB. Le RDS marche quand meme.", flush=True)
            else:
                port.close()
                return None, False
            port.write(b"x\n")
            return port, sound
        except Exception:
            # The reconnect loop does not own the port until connect() returns.
            port.close()
            raise

    def serial_loop(self):
        import serial
        bauds, turn = (2000000, 1500000), 0
        while True:
            try:
                port, sound = self.connect(bauds[turn % 2])
                if not port:
                    print("La radio ne repond pas (menu ouvert, ou port pris ?), nouvel essai...", flush=True)
                    time.sleep(4.5)
                    continue
                with self.lock:
                    self.port = port
                self.read(port, sound)
                turn += 1                                   # Pas un son correct a cette vitesse
            except serial.SerialException as error:
                print(f"Port serie : {error}", flush=True)
            with self.lock:
                old, self.port = self.port, None
            if old:
                try:
                    old.write(b"~Z\n")
                finally:
                    old.close()
            time.sleep(4.5)                                 # La radio revient a 115200

    def read(self, port, sound):
        splitter, repair, resampler, order = Splitter(), Repair(), Resampler(), InOrder(self.send)
        beat, last, started = 0, time.time(), time.time()
        while True:
            now = time.time()
            if sound and now - beat > 1:
                self.send(b"~H\n")
                beat = now
            if not sound and now - started > 20:            # Allume dans le menu entre-temps ?
                return
            lines, frames = splitter.feed(port.read(max(1, port.in_waiting)))
            self.stats["abimees"] = splitter.bad
            for line in lines:
                self.stats["lignes RDS"] += line[:1] == b"R"
                self.text(line)
            if lines or frames:
                last = now
            elif now - last > 6:
                return                                      # Plus rien
            if sound and not frames and now - started > 6 and not self.stats["blocs"]:
                return
            frames = order.run(frames, now)
            self.stats["trames perdues"], self.stats["trames redemandees"] = order.lost, order.asked
            if frames:
                self.stats["blocs"] += BLOCKS * len(frames)
                rate = RATES[frames[-1][2] & 1]
                if self.out:                                # Les deux horloges ne vont pas pile a la meme vitesse
                    rate *= 1 + max(-0.002, min(0.002, (len(self.buffer) / (OUT * 4) - 0.12) * 0.02))
                self.sound(resampler.run(repair.run(b"".join(f[4:-1] for f in frames), frames[-1][2] & 2 > 0), rate))
                self.stats["blocs repares"] = repair.lost

    # ---- XDR-GTK, fm-dx-webserver
    def text(self, line):
        for c in list(self.clients):
            try:
                c.sendall(line)
            except OSError:
                pass

    def control(self, c):
        try:
            c.settimeout(10)
            c.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            salt = "".join(secrets.choice(string.ascii_letters + string.digits) for _ in range(16))
            c.sendall(salt.encode() + b"\n")
            f = c.makefile("rb")
            wanted = hashlib.sha1((salt + self.o.mdp).encode()).hexdigest()      # SHA-1 : impose par XDR-GTK
            if not hmac.compare_digest(f.readline(100).strip().lower(), wanted.encode()):
                c.sendall(b"a0\n")
                return
            c.settimeout(None)
            c.sendall(b"o1,0\n")
            self.clients.append(c)
            while line := f.readline(200):
                line = line.rstrip(b"\r\n")
                # Une seule commande entiere : ce qui depasse ou contient ~ pourrait devenir une commande du cable. Quitter (X) ne concerne que ce programme-la
                if 0 < len(line) <= 16 and line.isascii() and line.decode("latin1").isprintable() and b"~" not in line and line[:1] != b"X":
                    self.send(line + b"\n")
        except OSError:
            pass
        finally:
            if c in self.clients:
                self.clients.remove(c)
            c.close()

    def http(self, c):
        q = queue.Queue(200)
        try:
            c.settimeout(5)
            c.recv(2048)
            c.sendall(b"HTTP/1.1 200 OK\r\nContent-Type: audio/wav\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n"
                      b"RIFF\xff\xff\xff\x7fWAVEfmt \x10\0\0\0\x01\0\x02\0\x80\xbb\0\0\0\xee\x02\0\x04\0\x10\0data\xdb\xff\xff\x7f")
            self.listeners.append(q)
            while True:
                c.sendall(q.get())
        except OSError:
            pass
        finally:
            if q in self.listeners:
                self.listeners.remove(q)
            c.close()

    def serve(self, port, handler):
        s = socket.create_server(("0.0.0.0" if self.o.reseau else "127.0.0.1", port))

        def loop():
            while True:
                threading.Thread(target=handler, args=(s.accept()[0],), daemon=True).start()
        threading.Thread(target=loop, daemon=True).start()

    def run(self):
        self.open_output()
        self.serve(self.o.port, self.control)
        self.serve(self.o.http, self.http)
        threading.Thread(target=self.serial_loop, daemon=True).start()
        print(f"RDS et commandes : 127.0.0.1:{self.o.port}   Son : http://127.0.0.1:{self.o.http}/   Arret : Ctrl+C", flush=True)
        end = time.time() + self.o.duree if self.o.duree else None
        try:
            while not end or time.time() < end:
                time.sleep(5)
                print("  ".join(f"{k} {v}" for k, v in self.stats.items()), f" programmes {len(self.clients)}", flush=True)
        except KeyboardInterrupt:
            pass
        # Stop requesting samples before shutting down their source. Otherwise
        # the final wait drains the buffer and counts a spurious playback gap.
        if self.out:
            self.out.stop()
            self.out.close()
            self.out = None
        self.send(b"X\n~Z\n")
        time.sleep(0.2)


def test():
    rng = random.Random(1)
    blocks = bytes(rng.randrange(256) for _ in range(18 * BLOCKS * 50))
    stream, sent = b"", []
    for i in range(50):
        body = bytes([0, i]) + blocks[i * 72:(i + 1) * 72]
        sent.append(b"\xF5\x5F" + body + bytes([checksum(body)]))
        stream += sent[-1] + b"R%012X\n" % i
    s, lines, frames = Splitter(), [], []
    for i in range(0, len(stream), 13):                     # Coupe n'importe ou
        a, b = s.feed(stream[i:i + 13])
        lines += a
        frames += b
    assert frames == sent and lines == [b"R%012X\n" % i for i in range(50)] and s.bad == 0
    asked = []
    order = InOrder(asked.append)               # 3 trames perdues, renvoyees a la demande ; puis une jamais renvoyee
    got = order.run(sent[:10] + sent[13:20], 0) + order.run(sent[10:30], 0.02) + order.run(sent[31:33], 1) + order.run(sent[33:], 1.1)
    assert got == sent[:30] + sent[33:] and len(asked) == order.asked == 2 and order.lost == 3, (len(got), asked, order.lost)
    order = InOrder(asked.append)               # Renvoi arrive trop tard : rien en double, rien compte de trop
    got = order.run(sent[:10] + sent[13:20], 0) + order.run(sent[20:30], 1) + order.run(sent[10:40], 1.1)
    assert got == sent[:10] + sent[20:40] and order.lost == 10, (len(got), order.lost)
    two = decode(bytes([1, 0x10]) + bytes([2, 254] * 8) + bytes([2, 0x88]) + bytes([0x12, 0x34, 0xFF, 0xFE] * 4))
    assert two[0].tolist() == [256, -512] and two[8:10].tolist() == [[0x1234] * 2, [-2] * 2], two[:10]
    rounds = decode(bytes([1, 0x65]) + bytes([1, 255] * 7) + bytes([0x20, 0]), True)     # 3 * 128 puis 15/16 de l'avant + 256 ; -1 * 64
    assert rounds[0].tolist() == [384, -128] and rounds[1].tolist() == [616, -248], rounds[:2]
    s, damaged = Splitter(), stream[:500] + stream[501:]    # Un octet perdu : le reste passe
    assert len(s.feed(damaged)[1]) >= 48 and s.bad
    ramp = [bytes([n, 0]) + bytes([n]) * 16 for n in range(100)]
    fixed = Repair().run(b"".join(b for n, b in enumerate(ramp) if n not in (40, 41, 42)))
    assert len(fixed) == 800 and np.abs(np.diff(fixed[:, 0])).max() <= 256
    for rate in RATES:
        r, t = Resampler(), np.arange(40000)
        x = np.stack([8000 * np.sin(2 * np.pi * 1000 * t / rate), 8000 * np.sin(2 * np.pi * 12000 * t / rate)], 1)
        y = np.vstack([r.run(x[i:i + 32], rate) for i in range(0, len(x), 32)]).astype(float)
        assert abs(len(y) - len(x) * OUT / rate) < 40
        y = y[1000:41000]
        for c, f in enumerate((1000, 12000)):
            k = np.arange(len(y)) * 2 * np.pi * f / OUT
            basis = np.stack([np.sin(k), np.cos(k)], 1)
            rest = y[:, c] - basis @ np.linalg.lstsq(basis, y[:, c], rcond=None)[0]
            quality = 20 * np.log10(y[:, c].std() / rest.std())
            assert quality > 50, (rate, f, quality)
    print("Programme : OK")


if __name__ == "__main__":
    if sys.argv[1:] == ["test"]:
        test()
    elif sys.argv[1:] == ["sorties"]:
        import sounddevice
        print("\n".join(sorted({d["name"] for d in sounddevice.query_devices() if d["max_output_channels"] >= 2})))
    else:
        a = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
        a.add_argument("com")
        a.add_argument("--son", default="")
        a.add_argument("--mdp", default="")
        a.add_argument("--port", type=int, default=7373)
        a.add_argument("--http", type=int, default=8000)
        a.add_argument("--reseau", action="store_true")
        a.add_argument("--duree", type=float, default=0)
        options = a.parse_args()
        if options.reseau and not options.mdp:
            a.error("--reseau demande un mot de passe : --mdp")
        Hub(options).run()
