"""The whole firmware in the emulator of Espressif (QEMU), with a tuner in software. No radio needed.

    pio run -e emu            (or -e emu_attaky, and then "attaky" at the end of the line below)
    python tools/emu/run.py <path of qemu-system-xtensa> <seconds> ["<time>:<line for the USB port>" ...] [prof]

"<time>:@<pin> <ms>" holds a button (Attaky: 200 + the number of the key in src/attaky.h), "<time>:@r <clicks>" turns the knob, "<time>:!<file>" writes the screen (240 x 320 x 2 bytes RGB565, for compare.py;
needs EMU_FLAGS=-DEMU_SCREEN at the build).

The emulator counts 4 ns for every instruction, so the times are the same on every computer. They tell how much work there is, not what it takes on a
radio: there the flash and the bus of the screen cost time too. "prof" shows where the time goes (needs EMU_FLAGS=-DEMU_PROFILE at the build)."""
import socket, sys, subprocess, time, threading, re, collections, glob, os, shutil
qemu, seconds = sys.argv[1], float(sys.argv[2])
lines = [l for a in sys.argv[3:] for l in (open(a[1:], encoding="utf8").read().split("\n") if a[0] == "+" else [a]) if ":" in l]   # "+<file>": more of them
script = sorted((float(a.split(":", 1)[0]), a.split(":", 1)[1]) for a in lines)
s3 = "attaky" in sys.argv
folder = ".pio/build/emu_attaky/" if s3 else ".pio/build/emu/"
flash = bytearray(b"\xff" * (0x1000000 if s3 else 0x400000))
for at, name in ((0 if s3 else 0x1000, "bootloader"), (0x8000, "partitions"), (0x10000, "firmware")):
    data = open(folder + name + ".bin", "rb").read()
    flash[at:at + len(data)] = data
port = 45000 + os.getpid() % 9000
run = os.path.abspath(folder + "run%d" % port) + "/"; os.makedirs(run, exist_ok=True)
open(run + "screen", "wb").close()
image = run + "flash.img"                                 # Settings and files stay from one run to the next, unless "new" is given
kept = ".pio/emu_flash_attaky.img" if s3 else ".pio/emu_flash.img"
if os.path.exists(kept) and "new" not in sys.argv:
    old = open(kept, "rb").read()
    for a, b in ((0x9000, 0x10000), (0x420000, 0x520000)) if s3 else ((0x9000, 0xD000), (0x3C0000, 0x400000)): flash[a:b] = old[a:b]
open(image, "wb").write(flash)
p = subprocess.Popen([qemu, "-nographic", *(["-M", "esp32s3"] if s3 else ["-M", "esp32", "-m", "4M"]), "-drive", f"file={image},if=mtd,format=raw", "-global", f"driver=timer.{'esp32s3' if s3 else 'esp32'}.timg,property=wdt_disable,value=true",
                      *(["-icount", "shift=2,align=off,sleep=on"] if "count" in sys.argv else []), "-serial", "stdio", "-serial", "tcp:127.0.0.1:%d,server,nowait" % port, "-monitor", "none", "-semihosting"], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, cwd=run)
start, lines, pcs, keys = time.time(), [], [], None

screen, window, areas = bytearray(320 * 240 * 2), [0, 319, 0, 239], collections.Counter()

def watch(path):
    """Follows what goes to the display, as an ILI9341 does"""
    class Feed:
        def read(self, n):
            data = b""
            while len(data) < n:
                part = file.read(n - len(data))
                if not part:
                    if p.poll() is not None: return b""
                    time.sleep(0.02)
                data += part
            return data
    file, feed = open(path, "rb"), Feed(); command, data, x, y, half = 0, b"", 0, 0, b""
    while True:
        head = feed.read(1)
        if not head: return
        part = feed.read(head[0] & 127)
        if head[0] & 128:
            command, data, half = part[-1], b"", b""
            if command == 0x2C: x, y = window[0], window[2]
        elif command in (0x2A, 0x2B):
            data += part
            if len(data) >= 4: k = 2 * (command - 0x2A); window[k:k + 2] = int.from_bytes(data[:2], "big"), int.from_bytes(data[2:4], "big")
        elif command == 0x2C:
            part = half + part; areas[time.time() - start > seconds - 15, *window] += len(part); half = part[len(part) & ~1:]; at = 0
            while at + 1 < len(part):
                n = min(window[1] - x + 1, (len(part) - at) // 2)
                if n <= 0: break
                if y < 240 and x + n <= 320: screen[(y * 320 + x) * 2:(y * 320 + x + n) * 2] = part[at:at + 2 * n]
                at += 2 * n; x += n
                if x > window[1]: x = window[0]; y = y + 1 if y < window[3] else window[2]

def read():
    for raw in iter(p.stdout.readline, b""):
        line = raw.decode("latin1").rstrip()
        if line.startswith("#pc"): pcs.extend(int(x, 16) for x in line.split()[1:])
        elif not re.search(r"i2c|Wire|NOT_FOUND", line): print(f"{time.time() - start:6.1f} {line.encode('ascii', 'replace').decode()[:260]}", flush=True)
        lines.append(line)
thread = threading.Thread(target=read, daemon=True)
thread.start()
while True:
    try: keys = socket.create_connection(("127.0.0.1", port)); break
    except OSError: time.sleep(0.05)
threading.Thread(target=watch, args=(run + "screen",), daemon=True).start()
while time.time() - start < seconds and p.poll() is None:
    while script and time.time() - start >= script[0][0]:
        line = script.pop(0)[1]
        if line[0] == "@":                                            # A button or the knob, see tuner.cpp
            keys.sendall(line[1:].encode() + b"\n")
        elif line[0] == "!": open(line[1:], "wb").write(screen)
        else:
            p.stdin.write(line.encode() + b"\n")
            p.stdin.flush()
    if "prof" in sys.argv and len(pcs) >= 3000: break
    time.sleep(0.05)
p.kill()
p.wait()
thread.join(3)
if "once" not in sys.argv: os.replace(image, kept)
time.sleep(0.5)
shutil.rmtree(run, ignore_errors=True)
bad = [l for i, l in enumerate(lines) if re.search(r"Guru|abort\(\)|Backtrace|assert failed", l) and "#restart" not in "".join(lines[max(0, i - 4):i])]
print("CRASH" if bad else "no crash", *bad[:3])
for (late, *w), n in areas.most_common(60 if "areas" in sys.argv else 0):    # What was drawn most in the last 15 seconds
    if late: print(f"{n / 15000:8.1f} kB/s x {w[0]}-{w[1]} y {w[2]}-{w[3]}")
if pcs:
    tool = glob.glob(os.path.expanduser("~/.platformio/packages/toolchain-xtensa*/bin/xtensa-esp32-elf-addr2line.exe"))[0]
    names = subprocess.run([tool, "-f", "-C", "-e", folder + "firmware.elf"], input="\n".join(hex(x) for x in pcs), capture_output=True, text=True).stdout.split("\n")[::2]
    for name, n in collections.Counter(names).most_common(40): print(f"{100 * n / len(pcs):5.1f} % {name[:90]}")
