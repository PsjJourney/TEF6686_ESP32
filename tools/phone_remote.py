#!/usr/bin/env python3
"""Phone-friendly web remote for TEF6686_ESP32 (XDR-GTK over Wi-Fi).

Browsers cannot open a raw TCP socket, so this small relay runs on a PC/phone/NAS
on the same LAN: it speaks XDR-GTK to the tuner (TCP 7373, SHA1 salt login) and
serves a touch-friendly page on HTTP.

Usage:
    python tools/phone_remote.py --radio 192.168.1.50 --password 12345678
    python tools/phone_remote.py --radio tef.local --password 12345678 --port 8080
    python tools/phone_remote.py --radio 192.168.1.50 --http-user admin --http-password 1234

Then open http://<this-computer-IP>:8080 on the phone.
Pure Python standard library, no dependencies.
"""

import argparse
import base64
import getpass
import hashlib
import json
import re
import socket
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

STATE = {
    "connected": False,
    "authenticated": False,
    "message": "connecting...",
    "freq_khz": None,
    "band": None,          # "FM" / "AM"
    "stereo": None,        # "s" stereo / "m" mono / "M" AM
    "signal_dbuv": None,
    "wam": None,
    "usn": None,
    "bw_hz": None,
    "volume_db": 0,        # last volume set by this page (radio does not report it)
    "muted": False,
    "dx_scan": False,
    "autosquelch": None,
    "last_update": 0,
}

ALLOWED_CMD = re.compile(r"^(?:[A-Za-z0-9]{1,15})$")
ALLOWED_PREFIX = set("TMCYBWHJADGIKQZxXS")


class RadioLink:
    """Persistent XDR-GTK TCP client with auto-reconnect."""

    def __init__(self, host, port, password):
        self.host = host
        self.port = port
        self.password = password
        self.sock = None
        self.lock = threading.Lock()
        self.stop_event = threading.Event()
        self.thread = threading.Thread(target=self._run, daemon=True)

    def start(self):
        self.thread.start()

    def send(self, cmd):
        if not ALLOWED_CMD.match(cmd) or cmd[0] not in ALLOWED_PREFIX:
            return False, "command not allowed"
        with self.lock:
            if not self.sock or not STATE["authenticated"]:
                return False, "radio not connected"
            try:
                self.sock.sendall((cmd + "\n").encode("ascii"))
                return True, "ok"
            except OSError as exc:
                return False, str(exc)

    def _close(self):
        with self.lock:
            if self.sock:
                try:
                    self.sock.close()
                except OSError:
                    pass
                self.sock = None
        STATE["connected"] = False
        STATE["authenticated"] = False

    def _run(self):
        while not self.stop_event.is_set():
            try:
                self._session()
            except (OSError, ValueError) as exc:
                STATE["message"] = "radio error: %s" % exc
            finally:
                self._close()
            STATE["message"] = "reconnecting to %s:%d..." % (self.host, self.port)
            self.stop_event.wait(2.0)

    def _read_line(self, buf):
        """Return next line from buffered bytes, or None if incomplete."""
        while b"\n" in buf:
            raw, _, buf = buf.partition(b"\n")
            return raw.decode("ascii", "replace").strip(), buf
        return None, buf

    def _session(self):
        sock = socket.create_connection((self.host, self.port), timeout=5)
        sock.settimeout(None)
        with self.lock:
            self.sock = sock
        STATE["connected"] = True
        STATE["authenticated"] = False
        STATE["message"] = "logging in..."
        buf = b""

        # XDR-GTK sends a 16-character random lowercase salt on connect.
        deadline = time.monotonic() + 5
        while time.monotonic() < deadline:
            chunk = sock.recv(4096)
            if not chunk:
                raise ConnectionError("radio closed during login")
            buf += chunk
            line, buf = self._read_line(buf)
            if line is not None:
                break
        else:
            raise TimeoutError("no login salt from radio")

        if not re.fullmatch(r"[a-z]{16}", line or ""):
            raise ValueError("unexpected login greeting: %r" % line)

        digest = hashlib.sha1((line + self.password).encode("utf-8")).hexdigest()
        sock.sendall((digest + "\n").encode("ascii"))

        # Parse the login answer ('o1,0' or 'a0') together with any following lines.
        login_buf = buf
        authed = False
        deadline = time.monotonic() + 5
        while not authed and time.monotonic() < deadline:
            while True:
                answer, login_buf = self._read_line(login_buf)
                if answer is None:
                    break
                if answer == "o1,0":
                    authed = True
                    STATE["authenticated"] = True
                    STATE["message"] = "connected"
                elif answer == "a0":
                    raise ValueError("XDR-GTK password rejected")
            if authed:
                break
            chunk = sock.recv(4096)
            if not chunk:
                raise ConnectionError("radio closed during authentication")
            login_buf += chunk
        if not authed:
            raise TimeoutError("no login response")

        # Ask for the current frequency and stereo state once.
        self.send("x")
        buf = login_buf
        expect_signal = False
        while not self.stop_event.is_set():
            chunk = sock.recv(4096)
            if not chunk:
                raise ConnectionError("radio disconnected")
            buf += chunk
            while True:
                line, buf = self._read_line(buf)
                if line is None:
                    break
                self._parse(line)
                # Status group: "Sm"/"SM"/"Ss" followed by "<db>.<d>,<wam>,<usn>,<bw>"
                if line in ("Sm", "SM", "Ss"):
                    expect_signal = True
                elif expect_signal and re.fullmatch(r"\d+\.\d,\d+,\d+,\d+", line):
                    db, wam, usn, bw = line.split(",")
                    STATE["signal_dbuv"] = float(db)
                    STATE["wam"] = int(wam)
                    STATE["usn"] = int(usn)
                    STATE["bw_hz"] = int(bw) * 1000
                    expect_signal = False
                    STATE["last_update"] = time.time()

    def _parse(self, line):
        if not line:
            return
        tag = line[0]
        val = line[1:]
        if tag == "T" and val.isdigit():
            STATE["freq_khz"] = int(val)
            STATE["last_update"] = time.time()
        elif line in ("M0", "M1"):
            STATE["band"] = "FM" if line == "M0" else "AM"
        elif line in ("Sm", "SM", "Ss"):
            STATE["stereo"] = line[1]
        elif tag in ("W", "F", "Y", "H", "J", "Q", "B", "C") and val.lstrip("-").isdigit():
            if tag == "W":
                STATE["bw_hz"] = int(val)
            elif tag == "Y":
                n = int(val)
                STATE["muted"] = n == 0
                if n > 0:
                    STATE["volume_db"] = max(-10, min(10, (n - 40) // 10))
            elif tag == "H":
                STATE["autosquelch"] = int(val) == 1
            elif tag == "J":
                STATE["dx_scan"] = int(val) == 1
        STATE["last_update"] = time.time()


PAGE = r"""<!doctype html>
<html lang="zh-CN">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1,maximum-scale=1,user-scalable=no">
<title>TEF6686 遥控</title>
<style>
:root{--bg:#0d1117;--card:#161b22;--line:#30363d;--fg:#e6edf3;--dim:#8b949e;--accent:#ff7b72;--ok:#3fb950;--warn:#d29922}
*{box-sizing:border-box;-webkit-tap-highlight-color:transparent}
body{margin:0;background:var(--bg);color:var(--fg);font-family:-apple-system,BlinkMacSystemFont,"Segoe UI","Microsoft YaHei",sans-serif;user-select:none}
.wrap{max-width:480px;margin:0 auto;padding:12px}
.top{display:flex;justify-content:space-between;align-items:center;font-size:13px;color:var(--dim);margin-bottom:8px}
.dot{display:inline-block;width:8px;height:8px;border-radius:50%;background:var(--warn);margin-right:6px}
.dot.on{background:var(--ok)}
.card{background:var(--card);border:1px solid var(--line);border-radius:14px;padding:14px;margin-bottom:10px}
.freq{font-size:46px;font-weight:700;letter-spacing:1px;text-align:center;line-height:1.1;font-variant-numeric:tabular-nums}
.freq small{font-size:18px;color:var(--dim);margin-left:4px;font-weight:500}
.meta{display:flex;justify-content:center;gap:14px;margin-top:8px;font-size:12px;color:var(--dim)}
.meter{height:8px;background:#21262d;border-radius:4px;overflow:hidden;margin-top:12px}
.meter i{display:block;height:100%;width:0;background:linear-gradient(90deg,#3fb950,#d29922,#ff7b72);transition:width .2s}
.grid{display:grid;gap:8px}
.g2{grid-template-columns:repeat(2,1fr)}
.g3{grid-template-columns:repeat(3,1fr)}
.g4{grid-template-columns:repeat(4,1fr)}
button{background:#21262d;color:var(--fg);border:1px solid var(--line);border-radius:12px;padding:14px 8px;font-size:16px;font-weight:600;cursor:pointer}
button:active{background:#30363d;transform:scale(.98)}
button.big{font-size:22px;padding:18px 8px}
button.acc{background:#2b1d1d;border-color:#7d3c3c;color:var(--accent)}
button.active{background:#1b3a24;border-color:var(--ok);color:var(--ok)}
label{display:block;font-size:12px;color:var(--dim);margin:10px 0 6px}
input,select{width:100%;background:#0d1117;color:var(--fg);border:1px solid var(--line);border-radius:10px;padding:12px;font-size:18px;text-align:center}
input[type=number]{font-variant-numeric:tabular-nums}
.hint{font-size:11px;color:var(--dim);margin-top:6px;text-align:center}
</style>
</head>
<body>
<div class="wrap">
  <div class="top"><span><i id="dot" class="dot"></i><span id="status">连接中</span></span><span id="msg"></span></div>
  <div class="card">
    <div class="freq"><span id="freq">---</span><small id="unit">MHz</small></div>
    <div class="meta"><span id="band">--</span><span id="stereo">--</span><span id="sig">-- dBµV</span><span id="bw">--</span></div>
    <div class="meter"><i id="bar"></i></div>
  </div>
  <div class="card grid g3">
    <button class="big" onclick="step(-1)">− 调谐</button>
    <button class="big acc" onclick="seek(1)">搜索 ▶</button>
    <button class="big" onclick="step(1)">调谐 +</button>
    <button onclick="seek(-1)">◀ 搜索</button>
    <select id="stepSel" onchange="saveStep()">
      <option value="10">步进 10 kHz</option>
      <option value="100" selected>步进 100 kHz</option>
      <option value="1000">步进 1 MHz</option>
    </select>
    <button onclick="tuneInput()">输入频率</button>
  </div>
  <div class="card">
    <label>直接输入频率（FM 填 MHz，AM 填 kHz）</label>
    <div class="grid" style="grid-template-columns:1fr auto">
      <input id="freqInput" type="number" inputmode="decimal" placeholder="例如 101.1">
      <button class="acc" onclick="tuneInput()">调谐</button>
    </div>
    <div class="grid g2" style="margin-top:8px">
      <button id="btnFM" onclick="cmd('M0')">FM 频段</button>
      <button id="btnAM" onclick="cmd('M1')">AM 频段</button>
    </div>
  </div>
  <div class="card">
    <label>音量（dB）</label>
    <div class="grid g3">
      <button onclick="volume(-1)">− 音量</button>
      <button id="btnMute" class="acc" onclick="toggleMute()">静音</button>
      <button onclick="volume(1)">音量 +</button>
    </div>
    <label>带宽</label>
    <div class="grid g4">
      <button onclick="cmd('W0')">自动</button>
      <button onclick="cmd('W56000')">56 k</button>
      <button onclick="cmd('W114000')">114 k</button>
      <button onclick="cmd('W200000')">200 k</button>
    </div>
    <div class="grid g2" style="margin-top:8px">
      <button id="btnDX" onclick="toggleDX()">DX 扫描</button>
      <button id="btnSQ" onclick="toggleSQ()">自动静噪</button>
    </div>
    <div class="hint">XDR-GTK 协议 · 同一 Wi-Fi 下使用</div>
  </div>
</div>
<script>
const $ = id => document.getElementById(id);
let state = {}, busy = false;
try { $('stepSel').value = localStorage.getItem('step') || '100'; } catch(e){}
function saveStep(){ try{ localStorage.setItem('step',$('stepSel').value); }catch(e){} }
async function cmd(c){
  if(busy) return; busy = true;
  try {
    const r = await fetch('/api/cmd', {method:'POST', headers:{'Content-Type':'application/json'}, body:JSON.stringify({cmd:c})});
    const j = await r.json();
    if(!j.ok) alert('命令失败: ' + (j.error || ''));
  } catch(e) { alert('连接中继失败: ' + e); }
  busy = false;
}
function step(dir){
  if(state.freq_khz == null) return;
  const s = parseInt($('stepSel').value,10);
  cmd('T' + (state.freq_khz + dir * s));
}
function seek(dir){ cmd(dir > 0 ? 'C2' : 'C1'); }
function tuneInput(){
  let v = parseFloat($('freqInput').value);
  if(!(v > 0)) return;
  const khz = (state.band === 'AM') ? Math.round(v) : Math.round(v * 1000);
  cmd('T' + khz);
  $('freqInput').value = '';
}
function volume(d){
  let v = (state.volume_db || 0) + d;
  v = Math.max(-10, Math.min(10, v));
  state.volume_db = v;
  cmd('Y' + (40 + v * 10));
}
function toggleMute(){ cmd(state.muted ? 'Y' + (40 + (state.volume_db || 0) * 10) : 'Y0'); }
function toggleDX(){ cmd(state.dx_scan ? 'J0' : 'J1'); }
function toggleSQ(){ cmd(state.autosquelch ? 'H0' : 'H1'); }
function render(s){
  state = s;
  const on = s.connected && s.authenticated;
  $('dot').className = 'dot' + (on ? ' on' : '');
  $('status').textContent = on ? '已连接收音机' : '未连接';
  $('msg').textContent = s.message || '';
  if(s.freq_khz != null){
    const am = s.band === 'AM';
    $('freq').textContent = am ? s.freq_khz : (s.freq_khz / 1000).toFixed(3);
    $('unit').textContent = am ? 'kHz' : 'MHz';
  }
  $('band').textContent = s.band || '--';
  $('stereo').textContent = s.stereo === 's' ? '立体声' : (s.stereo === 'm' ? '单声道' : '--');
  $('sig').textContent = s.signal_dbuv != null ? s.signal_dbuv.toFixed(1) + ' dBµV' : '-- dBµV';
  $('bw').textContent = s.bw_hz ? (s.bw_hz/1000) + ' kHz' : '--';
  const pct = s.signal_dbuv != null ? Math.max(0, Math.min(100, (s.signal_dbuv - 5) / 55 * 100)) : 0;
  $('bar').style.width = pct + '%';
  $('btnFM').className = s.band === 'FM' ? 'active' : '';
  $('btnAM').className = s.band === 'AM' ? 'active' : '';
  $('btnDX').className = s.dx_scan ? 'active' : '';
  $('btnSQ').className = s.autosquelch ? 'active' : '';
  $('btnMute').textContent = s.muted ? '取消静音' : '静音';
}
async function poll(){
  try { const r = await fetch('/api/status'); render(await r.json()); }
  catch(e){ $('status').textContent = '中继离线'; }
  setTimeout(poll, 400);
}
poll();
</script>
</body>
</html>
"""


def make_handler(http_user, http_password):
    class Handler(BaseHTTPRequestHandler):
        def log_message(self, fmt, *args):
            pass

        def _auth(self):
            if not http_user:
                return True
            hdr = self.headers.get("Authorization", "")
            expected = "Basic " + base64.b64encode(
                ("%s:%s" % (http_user, http_password)).encode("utf-8")
            ).decode("ascii")
            return hdr == expected

        def _send(self, code, ctype, body, extra=None):
            self.send_response(code)
            self.send_header("Content-Type", ctype)
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Cache-Control", "no-store")
            if extra:
                for k, v in extra.items():
                    self.send_header(k, v)
            self.end_headers()
            self.wfile.write(body)

        def _json(self, obj, code=200):
            self._send(code, "application/json; charset=utf-8",
                       json.dumps(obj).encode("utf-8"))

        def do_GET(self):
            if not self._auth():
                self._send(401, "text/plain", b"Unauthorized",
                           {"WWW-Authenticate": 'Basic realm="TEF6686"'})
                return
            path = urlparse_path(self.path)
            if path == "/":
                self._send(200, "text/html; charset=utf-8", PAGE.encode("utf-8"))
            elif path == "/api/status":
                self._json(STATE)
            else:
                self._send(404, "text/plain", b"Not found")

        def do_POST(self):
            if not self._auth():
                self._send(401, "text/plain", b"Unauthorized")
                return
            if urlparse_path(self.path) != "/api/cmd":
                self._send(404, "text/plain", b"Not found")
                return
            try:
                length = int(self.headers.get("Content-Length", "0"))
                data = json.loads(self.rfile.read(min(length, 4096)).decode("utf-8"))
                cmd = str(data.get("cmd", "")).strip()
            except (ValueError, UnicodeDecodeError):
                self._json({"ok": False, "error": "bad request"}, 400)
                return
            ok, err = link.send(cmd)
            self._json({"ok": ok, "error": err if not ok else ""}, 200 if ok else 400)

    return Handler


def urlparse_path(path):
    return path.split("?", 1)[0]


def local_ips():
    """Best-effort LAN IPs of this machine, so the phone URL is easy to find."""
    ips = set()
    try:
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.connect(("8.8.8.8", 80))  # no packet is sent
        ips.add(s.getsockname()[0])
        s.close()
    except OSError:
        pass
    try:
        for info in socket.getaddrinfo(socket.gethostname(), None, socket.AF_INET):
            addr = info[4][0]
            if not addr.startswith("127."):
                ips.add(addr)
    except OSError:
        pass
    return sorted(ips)


def main():
    parser = argparse.ArgumentParser(description="Phone web remote for TEF6686_ESP32")
    parser.add_argument("--radio", default="tef.local",
                        help="tuner IP or mDNS hostname (default: tef.local)")
    parser.add_argument("--radio-port", type=int, default=7373)
    parser.add_argument("--password", help="XDRGTK password set in the tuner menu")
    parser.add_argument("--bind", default="0.0.0.0", help="HTTP bind address")
    parser.add_argument("--port", type=int, default=8080, help="HTTP port")
    parser.add_argument("--http-user", help="optional HTTP Basic Auth user")
    parser.add_argument("--http-password", help="optional HTTP Basic Auth password")
    args = parser.parse_args()

    password = args.password or getpass.getpass("XDRGTK password: ")
    global link
    link = RadioLink(args.radio, args.radio_port, password)
    link.start()

    server = ThreadingHTTPServer((args.bind, args.port),
                                  make_handler(args.http_user, args.http_password))
    server.daemon_threads = True
    for ip in local_ips():
        print("Phone remote: http://%s:%d" % (ip, args.port))
    if not local_ips():
        print("Phone remote: http://<this-PC-IP>:%d" % args.port)
    print("Tuner:        %s:%d" % (args.radio, args.radio_port))
    if args.http_user:
        print("HTTP auth:    user=%s" % args.http_user)
    print("Press Ctrl+C to stop.")
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        link.stop_event.set()
        link._close()
        server.server_close()


if __name__ == "__main__":
    main()
