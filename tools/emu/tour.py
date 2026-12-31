"""Every page of the menu and the other screens, in two versions side by side, to see that they look the same:
    python tools/emu/tour.py <qemu> <folder of the other version> [names]
Both built with EMU_FLAGS=-DEMU_SCREEN, and started once with "new" for 24 seconds. "attaky" among the names: that model."""
import os, shutil, subprocess, sys, time
import numpy as np
qemu, other = sys.argv[1:3]
s3 = ["attaky"] * ("attaky" in sys.argv)
MODE, BAND, BW, KNOB = (205, 206, 38, 202) if s3 else (26, 4, 25, 39)

def play(name, steps, at=14.0):
    """steps: (what, seconds after it, picture)"""
    out = ["10:x", "10.3:T106000", "10.8:X"]; n = 0
    for what, wait, shot in steps:
        if what: out.append(f"{at:.2f}:{what}")
        at += wait
        if shot: out.append(f"{at - 0.05:.2f}:!{{}}/{name}_{n:02d}.scr"); n += 1
    return out, at

def menu(item):
    steps = [(f"@{MODE} 1150", 1.7, True)] + [("@r -1", 0.25, False)] * item + [(f"@{KNOB} 60", 0.8, True)]
    for i in range(12):
        steps += [(f"@{KNOB} 60", 0.7, True), ("@r -1", 0.3, True), (f"@{KNOB} 60", 0.7, True), ("@r -1", 0.3, True)] if i % 3 else [("@r 1", 0.3, True)]
    return steps + [(f"@{MODE} 60", 0.7, True), (f"@{MODE} 60", 0.7, True), (f"@{MODE} 60", 0.7, True)]

def same(x, texts):
    """The text at the bottom runs through: is it one of the other version, some pixels further on?"""
    for right in (311, 201):
        a = x[220:239, 36:right]; w = right - 36
        for y in texts:
            b = y[220:239, 36:right]
            rows = [(x[:, s:] == y[:, :w - s]).all(1) for x, y, k in ((a, b, 1), (b, a, -1)) for s in range(w - 30)[::k]]   # Over all the shifts, one after the other
            if any((r | q).all() for r, q in zip(rows, rows[1:] + rows[-1:])): return right        # Half of it may be a pixel further already
    return 0

tours = {f"menu{i}": menu(i) for i in range(11)}
tours["main"] = [("", 0.5, True), (f"@{BAND} 1300", 2, True), (f"@{MODE} 60", 1, True), (f"@{BW} 60", 1, True), ("@r -1", 0.4, True), (f"@{BW} 60", 1, True), (f"@{MODE} 60", 1, True), ("@r -1", 1, True),
                 (f"@{BAND} 60", 1.5, True), (f"@{BAND} 60", 1.5, True), (f"@{BAND} 60", 1.5, True), (f"@{BAND} 60", 1.5, True), (f"@{KNOB} 60", 1, True), (f"@{BW} 1300", 2, True), (f"@{MODE} 60", 1, True), ("", 2, True), ("", 4, True)]
tours["text"] = [("", 16, False)] + [("", 0.7, True)] * 24                                      # All of the RDS is there
tours["advanced"] = [("", 16, False), (f"@{BAND} 1300", 4, True)] + [("", 0.7, True)] * 24
tours["back"] = [(f"@{MODE} 1150", 1.7, True), (f"@{MODE} 60", 20, True), (f"@{BAND} 1300", 20, True), (f"@{BAND} 60", 3, True), (f"@{BAND} 1300", 20, True)]
tours["lost"] = [("", 14, False), (f"@{BAND} 1300", 4, True), ("T100000", 6, True), ("T106000", 16, True), (f"@{MODE} 60", 3, True), (f"@{BW} 60", 6, True), ("T100000", 5, True), ("T106000", 8, True), (f"@{BW} 60", 3, True)]
tours["bwlong"] = [("", 3, True), (f"@{BAND} 60", 1.5, True), (f"@{BW} 1300", 2, True), (f"@{MODE} 60", 1, True), ("", 2, True), ("", 3, True)]
tours["bwlong2"] = [("", 3, True)] + [(f"@{BAND} 60", 1.5, True)] * 4 + [(f"@{KNOB} 60", 1, True), (f"@{BW} 1300", 2, True), (f"@{MODE} 60", 1, True), ("", 2, True), ("", 3, True)]
tours["leave"] = [("", 8, True), (f"@{MODE} 1150", 1.7, True), ("@r -1", 0.25, False), ("@r -1", 0.25, False), (f"@{KNOB} 60", 0.8, True), (f"@{MODE} 60", 0.7, True), (f"@{MODE} 60", 0.3, True)] + [("", 0.3, True)] * 12 + [("", 3, True)] * 3
names = [n for n in sys.argv[3:] if n != "attaky"] or list(tours)
runs = []
for name in names:
    while sum(p.poll() is None for _, _, p in runs) > 6: time.sleep(0.2)                       # With more at once they no longer keep step
    for k, home in enumerate((other, ".")):
        shots = os.path.abspath(home + "/.pio/tour/" + name); shutil.rmtree(shots, ignore_errors=True); os.makedirs(shots)
        lines, end = play(name, tours[name]); script = shots + "/script"
        open(script, "w").write("\n".join(lines).replace("{}", shots.replace("\\", "/")))
        runs.append((name, shots, subprocess.Popen([sys.executable, "-u", "tools/emu/run.py", qemu, str(end + 1), "once", *s3, "+" + script], cwd=home, stdout=open(shots + "/log.txt", "w"), stderr=subprocess.STDOUT)))
for _, _, p in runs: p.wait()
bad = 0
for (name, a, _), (_, b, _) in zip(runs[::2], runs[1::2]):
    for log in (a, b):
        text = open(log + "/log.txt").read()
        if "no crash" not in text: bad += 1; print(name, log, text[text.rfind('CRASH'):][:200])
    files = sorted(f for f in os.listdir(a) if f.endswith(".scr")); seen = set(); off = 0
    for f in files:
        x, y = (np.fromfile(d + "/" + f, ">u2").reshape(240, 320) for d in (a, b)); seen.add(x.tobytes())
        if (x[220:239, 36:311] != y[220:239, 36:311]).any():
            right = same(y, [np.fromfile(a + "/" + g, ">u2").reshape(240, 320) for g in files])
            if right: y[220:239, 36:right] = x[220:239, 36:right]
        d = np.argwhere(x != y)
        if len(d): bad += 1; off += 1
        if len(d) and off <= 4: print(f, len(d), "pixels differ, x", d[:, 1].min(), "-", d[:, 1].max(), "y", d[:, 0].min(), "-", d[:, 0].max())
    print(name, len(files), "screens,", len(seen), "different ones,", off, "not the same")
print("bad", bad)
