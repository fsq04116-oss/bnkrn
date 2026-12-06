#!/usr/bin/env python3
"""
bnkrn 授权 / 载荷分发 / 产品站 服务 —— 单文件, 只用 Python 标准库。

页面
----
公开
  GET  /                  产品介绍（含统计、最新版本、下载、验证入口）
  GET  /verify            产品验证（卡密 / 设备指纹查询）
  GET  /changelog         版本更新记录
  GET  /download          下载最新加载器
  GET  /api/v1/health     健康检查
  GET  /api/v1/version    最新版本（加载器启动时可查）
  POST /api/v1/verify     验证卡密或设备指纹
设备
  POST /api/v1/register   {fp,kver,pub,brand,model,os,sdk,abi}
  POST /api/v1/payload    {fp,kver}
后台（HTTPS）
  /admin  /admin/cards  /admin/devices  /admin/payloads  /admin/versions
  /admin/logs  /admin/settings
"""
import base64
import hashlib
import hmac
import html
import json
import os
import re
import secrets
import shutil
import sqlite3
import struct
import sys
import threading
import time
import urllib.parse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

BASE = os.path.dirname(os.path.abspath(__file__))
DB_PATH = os.path.join(BASE, "data.db")
PAYLOAD_DIR = os.path.join(BASE, "payloads")
DL_DIR = os.path.join(BASE, "dl")
MASTER_PATH = os.path.join(BASE, "master.key")
SECRET_PATH = os.path.join(BASE, "session.key")

ADMIN_USER = "jujuenb"
ADMIN_PASS = "asd258258"
VER = "2.0.0"
PORT = int(os.environ.get("BNKRN_PORT", "8088"))
SITE = "bnkrn.jujue.sbs"

# ---------------------------------------------------------------- 工具

def now() -> int:
    return int(time.time())


def b64e(b: bytes) -> str:
    return base64.b64encode(b).decode()


def b64d(s: str) -> bytes:
    return base64.b64decode(s)


def hx(b: bytes) -> str:
    return b.hex()


def unhx(s: str) -> bytes:
    return bytes.fromhex(s)


def fp_hash(fp: str) -> str:
    return hashlib.sha256(("bnkrn|" + fp).encode()).hexdigest()[:32]


def read_file(path: str, default: bytes = b"") -> bytes:
    try:
        with open(path, "rb") as f:
            return f.read()
    except OSError:
        return default


MASTER = read_file(MASTER_PATH)
SECRET = read_file(SECRET_PATH)

# ---------------------------------------------------------------- ChaCha20

def _rotl(v, c):
    return ((v << c) | (v >> (32 - c))) & 0xFFFFFFFF


def _qr(x, a, b, c, d):
    x[a] = (x[a] + x[b]) & 0xFFFFFFFF; x[d] ^= x[a]; x[d] = _rotl(x[d], 16)
    x[c] = (x[c] + x[d]) & 0xFFFFFFFF; x[b] ^= x[c]; x[b] = _rotl(x[b], 12)
    x[a] = (x[a] + x[b]) & 0xFFFFFFFF; x[d] ^= x[a]; x[d] = _rotl(x[d], 8)
    x[c] = (x[c] + x[d]) & 0xFFFFFFFF; x[b] ^= x[c]; x[b] = _rotl(x[b], 7)


def _chacha_block(key: bytes, nonce: bytes, counter: int) -> bytes:
    st = [0x61707865, 0x3320646e, 0x79622d32, 0x6b206574]
    st += list(struct.unpack("<8I", key))
    st += [counter]
    st += list(struct.unpack("<3I", nonce))
    x = list(st)
    for _ in range(10):
        _qr(x, 0, 4, 8, 12); _qr(x, 1, 5, 9, 13)
        _qr(x, 2, 6, 10, 14); _qr(x, 3, 7, 11, 15)
        _qr(x, 0, 5, 10, 15); _qr(x, 1, 6, 11, 12)
        _qr(x, 2, 7, 8, 13); _qr(x, 3, 4, 9, 14)
    return struct.pack("<16I", *[(x[i] + st[i]) & 0xFFFFFFFF for i in range(16)])


def chacha20_xor(data: bytes, key: bytes, nonce: bytes) -> bytes:
    out = bytearray(data)
    ctr = 1
    off = 0
    while off < len(out):
        ks = _chacha_block(key, nonce, ctr)
        ctr += 1
        n = min(64, len(out) - off)
        for i in range(n):
            out[off + i] ^= ks[i]
        off += n
    return bytes(out)

# ---------------------------------------------------------------- X25519

P25519 = 2 ** 255 - 19
A24 = 121665


def x25519(k: bytes, u: bytes) -> bytes:
    kb = int.from_bytes(k, "little") & ~7 & ((1 << 255) - 1)
    kb |= 1 << 254
    x1 = int.from_bytes(u, "little") & ((1 << 255) - 1)
    x1 %= P25519
    x2, z2, x3, z3 = 1, 0, x1, 1
    swap = 0
    for t in range(254, -1, -1):
        kt = (kb >> t) & 1
        swap ^= kt
        if swap:
            x2, x3 = x3, x2
            z2, z3 = z3, z2
        swap = kt
        a = (x2 + z2) % P25519
        aa = a * a % P25519
        b = (x2 - z2) % P25519
        bb = b * b % P25519
        e = (aa - bb) % P25519
        c = (x3 + z3) % P25519
        d = (x3 - z3) % P25519
        da = d * a % P25519
        cb = c * b % P25519
        x3 = (da + cb) ** 2 % P25519
        z3 = x1 * (da - cb) ** 2 % P25519
        x2 = aa * bb % P25519
        z2 = e * (aa + A24 * e) % P25519
    if swap:
        x2, x3 = x3, x2
        z2, z3 = z3, z2
    return (x2 * pow(z2, P25519 - 2, P25519) % P25519).to_bytes(32, "little")


def x25519_base(k: bytes) -> bytes:
    return x25519(k, (9).to_bytes(32, "little"))


SEAL_INFO = b"bnkrn-seal-v1"
MAC_INFO = b"bnkrn-mac-v1"


def _derive(shared: bytes, epk: bytes, dpk: bytes):
    k_enc = hashlib.sha256(SEAL_INFO + shared + epk + dpk).digest()
    k_mac = hashlib.sha256(MAC_INFO + shared + epk + dpk).digest()
    return k_enc, k_mac


def seal(device_pub: bytes, plain: bytes) -> dict:
    esk = secrets.token_bytes(32)
    epk = x25519_base(esk)
    shared = x25519(esk, device_pub)
    k_enc, k_mac = _derive(shared, epk, device_pub)
    nonce = secrets.token_bytes(12)
    ct = chacha20_xor(plain, k_enc, nonce)
    tag = hmac.new(k_mac, epk + nonce + ct, hashlib.sha256).digest()[:16]
    return dict(epk=hx(epk), nonce=hx(nonce), tag=hx(tag), ct=ct)

# ---------------------------------------------------------------- DB

def db() -> sqlite3.Connection:
    c = sqlite3.connect(DB_PATH)
    c.row_factory = sqlite3.Row
    c.execute("PRAGMA journal_mode=WAL")
    return c


SCHEMA = """
CREATE TABLE IF NOT EXISTS admin(
  id INTEGER PRIMARY KEY, user TEXT UNIQUE, salt TEXT, pw TEXT, created INTEGER);
CREATE TABLE IF NOT EXISTS cards(
  id INTEGER PRIMARY KEY, code TEXT UNIQUE, note TEXT, days INTEGER DEFAULT 30,
  max_devices INTEGER DEFAULT 1, status TEXT DEFAULT 'active',
  created INTEGER, used INTEGER DEFAULT 0);
CREATE TABLE IF NOT EXISTS devices(
  id INTEGER PRIMARY KEY, fph TEXT UNIQUE, fp TEXT, pub TEXT, kver TEXT,
  brand TEXT, model TEXT, os TEXT, sdk TEXT, abi TEXT,
  card_id INTEGER, first_seen INTEGER, last_seen INTEGER,
  status TEXT DEFAULT 'active', reqs INTEGER DEFAULT 0);
CREATE TABLE IF NOT EXISTS payloads(
  kver TEXT PRIMARY KEY, size INTEGER, sha256 TEXT, updated INTEGER);
CREATE TABLE IF NOT EXISTS versions(
  id INTEGER PRIMARY KEY, ver TEXT, notes TEXT, file TEXT, sha256 TEXT,
  size INTEGER, created INTEGER, latest INTEGER DEFAULT 1);
CREATE TABLE IF NOT EXISTS logs(
  id INTEGER PRIMARY KEY, ts INTEGER, ip TEXT, action TEXT, detail TEXT);
CREATE TABLE IF NOT EXISTS settings(k TEXT PRIMARY KEY, v TEXT);
"""

MIGRATIONS = {
    "devices": [("brand", "TEXT"), ("model", "TEXT"), ("os", "TEXT"),
                ("sdk", "TEXT"), ("abi", "TEXT")],
}


def init_db() -> None:
    os.makedirs(PAYLOAD_DIR, exist_ok=True)
    os.makedirs(DL_DIR, exist_ok=True)
    c = db()
    c.executescript(SCHEMA)
    # 老库平滑升级
    have = {r["name"] for r in c.execute("PRAGMA table_info(devices)")}
    for col, typ in MIGRATIONS["devices"]:
        if col not in have:
            c.execute("ALTER TABLE devices ADD COLUMN %s %s" % (col, typ))
    if c.execute("SELECT COUNT(*) n FROM admin").fetchone()["n"] == 0:
        salt = secrets.token_bytes(16)
        pw = hashlib.pbkdf2_hmac("sha256", ADMIN_PASS.encode(), salt, 120000)
        c.execute("INSERT INTO admin(user,salt,pw,created) VALUES(?,?,?,?)",
                  (ADMIN_USER, hx(salt), hx(pw), now()))
    for k, v in (("open_mode", "1"), ("online_window", "300"),
                 ("site_title", "BNKRN 内核驱动"),
                 ("site_desc", "面向 Android 的底层内存与调试增强工具。内存读写、差异快照、指针反查、条件断点、诊断面板一站到位，Android 12 到 17 全系适配，一机一授权，自动更新。")):
        c.execute("INSERT OR IGNORE INTO settings(k,v) VALUES(?,?)", (k, v))
    c.commit()
    c.close()


def setting(key: str, default: str = "") -> str:
    c = db()
    r = c.execute("SELECT v FROM settings WHERE k=?", (key,)).fetchone()
    c.close()
    return r["v"] if r else default


def log(ip: str, action: str, detail: str) -> None:
    c = db()
    c.execute("INSERT INTO logs(ts,ip,action,detail) VALUES(?,?,?,?)",
              (now(), ip, action, detail[:500]))
    c.commit()
    c.close()


def pick_payload(kver: str):
    parts = kver.split(".")
    if len(parts) < 2:
        return None
    want = "%s.%s" % (parts[0], parts[1])
    best = None
    for name in os.listdir(PAYLOAD_DIR):
        if not name.endswith(".ko"):
            continue
        k = name[:-3]
        if not k.startswith(want + ".") and k != want:
            continue
        try:
            pl = int(k.split(".")[2])
        except (IndexError, ValueError):
            pl = 0
        if best is None or pl > best[0]:
            best = (pl, k)
    return best[1] if best else None


def stats() -> dict:
    c = db()
    win = int(setting("online_window", "300") or 300)
    day = now() - (now() % 86400)
    s = {}
    s["devices"] = c.execute("SELECT COUNT(*) n FROM devices").fetchone()["n"]
    s["online"] = c.execute("SELECT COUNT(*) n FROM devices WHERE last_seen>=?",
                            (now() - win,)).fetchone()["n"]
    s["today"] = c.execute("SELECT COUNT(*) n FROM devices WHERE first_seen>=?",
                           (day,)).fetchone()["n"]
    s["active7"] = c.execute("SELECT COUNT(*) n FROM devices WHERE last_seen>=?",
                             (now() - 7 * 86400,)).fetchone()["n"]
    s["reqs"] = c.execute("SELECT COALESCE(SUM(reqs),0) n FROM devices").fetchone()["n"]
    s["reqs_today"] = c.execute("SELECT COUNT(*) n FROM logs WHERE ts>=? AND action='payload'",
                                (day,)).fetchone()["n"]
    s["cards"] = c.execute("SELECT COUNT(*) n FROM cards").fetchone()["n"]
    s["cards_used"] = c.execute("SELECT COUNT(*) n FROM cards WHERE used>0").fetchone()["n"]
    s["models"] = c.execute(
        "SELECT COALESCE(NULLIF(model,''),'未知') m, COUNT(*) n FROM devices "
        "GROUP BY m ORDER BY n DESC LIMIT 10").fetchall()
    s["kernels"] = c.execute(
        "SELECT COALESCE(NULLIF(kver,''),'未知') k, COUNT(*) n FROM devices "
        "GROUP BY k ORDER BY n DESC LIMIT 10").fetchall()
    s["os"] = c.execute(
        "SELECT COALESCE(NULLIF(os,''),'未知') o, COUNT(*) n FROM devices "
        "GROUP BY o ORDER BY n DESC LIMIT 8").fetchall()
    c.close()
    return s

# ---------------------------------------------------------------- 会话

def sign_session(user: str, exp: int) -> str:
    msg = ("%s|%d" % (user, exp)).encode()
    mac = hmac.new(SECRET, msg, hashlib.sha256).digest()[:16]
    return b64e(msg + b"|" + mac)


def check_session(tok: str):
    try:
        raw = b64d(tok)
    except Exception:
        return None
    if raw.count(b"|") < 2:
        return None
    msg, mac = raw.rsplit(b"|", 1)
    want = hmac.new(SECRET, msg, hashlib.sha256).digest()[:16]
    if not hmac.compare_digest(mac, want):
        return None
    user, exp = msg.decode().split("|")
    return user if int(exp) >= now() else None


RATE = {}
RATE_LOCK = threading.Lock()


def rate_ok(ip: str, limit: int = 60, window: int = 60) -> bool:
    t = now()
    with RATE_LOCK:
        cnt, start = RATE.get(ip, (0, t))
        if t - start > window:
            cnt, start = 0, t
        cnt += 1
        RATE[ip] = (cnt, start)
        return cnt <= limit

# ---------------------------------------------------------------- 样式

CSS = """
:root{--bg:#0a0e13;--card:#131a23;--line:#22303f;--fg:#dbe7f3;--dim:#7c93a8;
--acc:#39d0a0;--acc2:#3aa0ff;--warn:#e0a34a;--err:#e05a5a}
*{box-sizing:border-box}
body{margin:0;background:var(--bg);color:var(--fg);
font:14px/1.65 ui-sans-serif,system-ui,"Segoe UI",Roboto,"Noto Sans SC",sans-serif}
a{color:var(--acc);text-decoration:none} a:hover{text-decoration:underline}
.wrap{max-width:1080px;margin:0 auto;padding:24px}
.nav{display:flex;gap:18px;align-items:center;border-bottom:1px solid var(--line);
padding:14px 0;margin-bottom:26px;flex-wrap:wrap}
.nav b{font-size:16px;letter-spacing:.5px}
.nav .sp{flex:1}
.card{background:var(--card);border:1px solid var(--line);border-radius:12px;
padding:20px;margin-bottom:18px}
h1{font-size:24px;margin:0 0 8px} h2{font-size:15px;margin:0 0 12px;color:var(--dim)}
.sub{color:var(--dim)}
table{width:100%;border-collapse:collapse;font-size:13px}
th,td{text-align:left;padding:8px 10px;border-bottom:1px solid var(--line);vertical-align:top}
th{color:var(--dim);font-weight:500}
tr:hover td{background:#18212c}
input,select,textarea{background:#0e151d;border:1px solid var(--line);color:var(--fg);
border-radius:8px;padding:9px 11px;font:inherit;width:100%}
button{background:var(--acc);color:#06231a;border:0;border-radius:8px;padding:10px 18px;
font-weight:600;cursor:pointer}
button.gray{background:#2a3644;color:var(--fg)} button.red{background:#7a2b2b;color:#ffd9d9}
.row{display:flex;gap:12px;flex-wrap:wrap;align-items:flex-end}
.row>div{flex:1;min-width:150px}
.k{color:var(--dim);font-size:12px}
.mono{font-family:ui-monospace,Menlo,Consolas,monospace;font-size:12px}
.ok{color:var(--acc)} .bad{color:var(--err)} .warn{color:var(--warn)}
.grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(160px,1fr));gap:14px}
.big{font-size:26px;font-weight:600;letter-spacing:.5px}
.pill{display:inline-block;padding:1px 9px;border-radius:99px;font-size:11px;
border:1px solid var(--line);color:var(--dim)}
.hero{background:linear-gradient(135deg,#122439,#0c1622);border:1px solid var(--line);
border-radius:14px;padding:34px;margin-bottom:22px}
.hero h1{font-size:30px}
.hero .lead{font-size:16px;color:#a9c3d8;margin-top:10px;max-width:760px}
.feat{display:grid;grid-template-columns:repeat(auto-fit,minmax(240px,1fr));gap:14px}
.feat .it{background:#111a24;border:1px solid var(--line);border-radius:12px;padding:16px}
.feat .it .ic{font-size:20px}
.feat .it b{display:block;margin:8px 0 4px;font-size:14px}
.feat .it span{color:var(--dim);font-size:13px;line-height:1.6}
.kern{display:flex;gap:10px;flex-wrap:wrap}
.kern div{background:#111a24;border:1px solid var(--line);border-radius:10px;padding:10px 14px;text-align:center;min-width:110px}
.kern b{display:block;font-size:13px}
.kern span{color:var(--dim);font-size:12px}
details{background:#111a24;border:1px solid var(--line);border-radius:10px;padding:12px 16px;margin-bottom:10px}
details summary{cursor:pointer;font-weight:600}
details p{color:var(--dim);margin:8px 0 0}
.dl{display:flex;gap:14px;flex-wrap:wrap;align-items:center}
.dl .meta{color:var(--dim);font-size:13px}
foot{display:block;color:var(--dim);font-size:12px;text-align:center;margin:26px 0 10px}
.tag{display:inline-block;margin:0 6px 6px 0;padding:3px 10px;border-radius:99px;
background:#18293a;color:#9fc2dd;font-size:12px}
.btn{display:inline-block;background:var(--acc);color:#06231a;border-radius:9px;
padding:11px 20px;font-weight:700}
.btn.sec{background:#22303f;color:var(--fg)}
pre{background:#0c141d;border:1px solid var(--line);border-radius:8px;padding:12px;
overflow:auto;font-size:12px}
"""


def page(title: str, body: str, user: str = "", public: bool = False) -> bytes:
    if public:
        nav = ('<div class="nav"><b>BNKRN</b><a href="/">产品介绍</a>'
               '<a href="/changelog">版本更新</a><a href="/verify">产品验证</a>'
               '<a href="/download">下载</a><span class="sp"></span>'
               '<a href="/admin" class="k">后台</a></div>')
    elif user:
        nav = ('<div class="nav"><b>BNKRN 控制台</b><a href="/admin">概览</a>'
               '<a href="/admin/cards">卡密</a><a href="/admin/devices">设备</a>'
               '<a href="/admin/payloads">载荷</a><a href="/admin/versions">版本</a>'
               '<a href="/admin/logs">日志</a><a href="/admin/settings">设置</a>'
               '<span class="sp"></span><span class="k">%s</span>'
               '<a href="/admin/logout" class="k">退出</a></div>') % html.escape(user)
    else:
        nav = ""
    doc = ("<!doctype html><meta charset=utf-8><meta name=viewport "
           "content='width=device-width,initial-scale=1'><title>%s</title>"
           "<style>%s</style><div class=wrap>%s%s</div>") % (
        html.escape(title), CSS, nav, body)
    return doc.encode()


def fmt_ts(t) -> str:
    return time.strftime("%Y-%m-%d %H:%M", time.localtime(t)) if t else "-"


def human(n) -> str:
    n = int(n or 0)
    for unit in ("", "K", "M", "G"):
        if n < 1000:
            return "%s%s" % (n, unit)
        n //= 1000
    return str(n)

# ---------------------------------------------------------------- 处理

class H(BaseHTTPRequestHandler):
    server_version = "bnkrn/" + VER
    protocol_version = "HTTP/1.1"

    def ip(self) -> str:
        return self.headers.get("X-Real-IP") or self.client_address[0]

    def body(self) -> bytes:
        n = int(self.headers.get("Content-Length") or 0)
        return self.rfile.read(n) if n > 0 else b""

    def json_body(self) -> dict:
        try:
            return json.loads(self.body().decode() or "{}")
        except Exception:
            return {}

    def send_json(self, obj, code=200):
        raw = json.dumps(obj, ensure_ascii=False).encode()
        self.send_response(code)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(raw)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(raw)

    def send_html(self, raw: bytes, code=200, cookie: str = ""):
        self.send_response(code)
        self.send_header("Content-Type", "text/html; charset=utf-8")
        self.send_header("Content-Length", str(len(raw)))
        if cookie:
            self.send_header("Set-Cookie", cookie)
        self.end_headers()
        self.wfile.write(raw)

    def send_file(self, path: str, name: str):
        raw = read_file(path)
        self.send_response(200)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Content-Disposition", 'attachment; filename="%s"' % name)
        self.send_header("Content-Length", str(len(raw)))
        self.end_headers()
        self.wfile.write(raw)

    def redirect(self, to: str, cookie: str = "", code: int = 302):
        self.send_response(code)
        self.send_header("Location", to)
        if cookie:
            self.send_header("Set-Cookie", cookie)
        self.send_header("Content-Length", "0")
        self.end_headers()

    def cookie(self, name: str) -> str:
        for part in (self.headers.get("Cookie") or "").split(";"):
            k, _, v = part.strip().partition("=")
            if k == name:
                return v
        return ""

    def admin(self):
        return check_session(self.cookie("sid"))

    def form(self) -> dict:
        raw = self.body().decode("utf-8", "replace")
        return {k: v[0] for k, v in urllib.parse.parse_qs(raw).items()}

    # ---------------- GET
    def do_GET(self):
        u = urllib.parse.urlparse(self.path)
        p = u.path
        if p == "/api/v1/health":
            return self.send_json({"ok": True, "ver": VER,
                                   "open": setting("open_mode") == "1"})
        if p == "/api/v1/version":
            return self.api_version()
        if p == "/":
            return self.public_home()
        if p == "/verify":
            return self.public_verify()
        if p == "/changelog":
            return self.public_changelog()
        if p == "/download":
            return self.public_download()
        if p.startswith("/admin"):
            return self.admin_get(p, u)
        if p == "/favicon.ico":
            self.send_response(204)
            self.end_headers()
            return
        self.send_json({"ok": False, "err": "not found"}, 404)

    # ---------------- POST
    def do_POST(self):
        u = urllib.parse.urlparse(self.path)
        p = u.path
        if p.startswith("/api/") and not rate_ok(self.ip()):
            return self.send_json({"ok": False, "err": "rate limited"}, 429)
        if p == "/api/v1/register":
            return self.api_register()
        if p == "/api/v1/payload":
            return self.api_payload()
        if p == "/api/v1/verify":
            return self.api_verify()
        if p.startswith("/admin"):
            return self.admin_post(p)
        self.send_json({"ok": False, "err": "not found"}, 404)

    # ---------------- 设备 API
    def api_register(self):
        d = self.json_body()
        fp = (d.get("fp") or "").strip()
        if len(fp) < 4 or len(d.get("pub") or "") != 64:
            return self.send_json({"ok": False, "err": "bad args"}, 400)
        ph = fp_hash(fp)
        fields = dict(kver=(d.get("kver") or "")[:40],
                      brand=(d.get("brand") or "")[:40],
                      model=(d.get("model") or "")[:60],
                      os=(d.get("os") or "")[:24],
                      sdk=(d.get("sdk") or "")[:8],
                      abi=(d.get("abi") or "")[:16])
        c = db()
        row = c.execute("SELECT * FROM devices WHERE fph=?", (ph,)).fetchone()
        if row:
            c.execute("UPDATE devices SET pub=?, last_seen=?, kver=?, brand=?, model=?, "
                      "os=?, sdk=?, abi=? WHERE fph=?",
                      (d["pub"], now(), fields["kver"], fields["brand"], fields["model"],
                       fields["os"], fields["sdk"], fields["abi"], ph))
            dev_id, status = row["id"], row["status"]
        else:
            cur = c.execute(
                "INSERT INTO devices(fph,fp,pub,kver,brand,model,os,sdk,abi,"
                "first_seen,last_seen) VALUES(?,?,?,?,?,?,?,?,?,?,?)",
                (ph, fp[:200], d["pub"], fields["kver"], fields["brand"], fields["model"],
                 fields["os"], fields["sdk"], fields["abi"], now(), now()))
            dev_id, status = cur.lastrowid, "active"
        c.commit()
        c.close()
        log(self.ip(), "register", "%s %s %s/%s" % (ph[:8], fields["kver"],
                                                    fields["brand"], fields["model"]))
        self.send_json({"ok": status == "active", "dev_id": dev_id,
                        "open": setting("open_mode") == "1",
                        "latest": self.latest_version(),
                        "err": "" if status == "active" else "device blocked"})

    def api_payload(self):
        d = self.json_body()
        fp = (d.get("fp") or "").strip()
        kver = (d.get("kver") or "").strip()[:40]
        if len(fp) < 4 or not kver:
            return self.send_json({"ok": False, "err": "bad args"}, 400)
        ph = fp_hash(fp)
        c = db()
        dev = c.execute("SELECT * FROM devices WHERE fph=?", (ph,)).fetchone()
        if not dev or not dev["pub"]:
            c.close()
            return self.send_json({"ok": False, "err": "not registered"}, 403)
        if dev["status"] != "active":
            c.close()
            return self.send_json({"ok": False, "err": "device blocked"}, 403)
        name = pick_payload(kver)
        if not name:
            c.close()
            return self.send_json({"ok": False, "err": "no payload for " + kver}, 404)
        if setting("open_mode") != "1" and not dev["card_id"]:
            c.close()
            return self.send_json({"ok": False, "err": "license required"}, 402)
        c.execute("UPDATE devices SET reqs=reqs+1, last_seen=? WHERE fph=?", (now(), ph))
        c.commit()
        c.close()

        plain = read_file(os.path.join(PAYLOAD_DIR, name + ".ko"))
        if not plain:
            return self.send_json({"ok": False, "err": "payload missing"}, 500)
        box = seal(unhx(dev["pub"]), plain)
        log(self.ip(), "payload", "%s %s -> %s" % (ph[:8], kver, name))
        self.send_json({"ok": True, "kver": name, "size": len(plain),
                        "epk": box["epk"], "nonce": box["nonce"],
                        "tag": box["tag"], "b64": b64e(box["ct"])})

    def api_verify(self):
        """产品验证: 卡密或设备指纹"""
        d = self.json_body()
        q = (d.get("q") or "").strip()
        if not q:
            return self.send_json({"ok": False, "err": "empty"}, 400)
        c = db()
        if q.upper().startswith("BN-"):
            r = c.execute("SELECT * FROM cards WHERE code=?", (q.upper(),)).fetchone()
            c.close()
            if not r:
                return self.send_json({"ok": True, "found": False, "type": "card",
                                       "msg": "卡密不存在"})
            return self.send_json({"ok": True, "found": True, "type": "card",
                                   "status": r["status"], "days": r["days"],
                                   "used": r["used"], "max_devices": r["max_devices"],
                                   "created": r["created"]})
        # 当指纹查: 直接匹配 / 匹配前 8 位哈希
        r = c.execute("SELECT * FROM devices WHERE fp LIKE ? OR fph LIKE ? "
                      "OR model LIKE ? OR brand LIKE ? LIMIT 1",
                      ("%" + q + "%", q.lower() + "%", "%" + q + "%", "%" + q + "%")).fetchone()
        c.close()
        if not r:
            return self.send_json({"ok": True, "found": False, "type": "device",
                                   "msg": "没有这台设备的记录"})
        return self.send_json({"ok": True, "found": True, "type": "device",
                               "brand": r["brand"], "model": r["model"], "os": r["os"],
                               "kver": r["kver"], "status": r["status"],
                               "first_seen": r["first_seen"], "last_seen": r["last_seen"],
                               "reqs": r["reqs"], "fph": r["fph"]})

    def api_version(self):
        c = db()
        v = c.execute("SELECT * FROM versions WHERE latest=1 ORDER BY id DESC LIMIT 1").fetchone()
        c.close()
        if not v:
            return self.send_json({"ok": True, "ver": "1.0.0", "notes": "", "size": 0})
        self.send_json({"ok": True, "ver": v["ver"], "notes": v["notes"],
                        "size": v["size"], "sha256": v["sha256"],
                        "url": "http://%s/download" % SITE, "created": v["created"]})

    def latest_version(self):
        c = db()
        v = c.execute("SELECT ver FROM versions WHERE latest=1 ORDER BY id DESC LIMIT 1").fetchone()
        c.close()
        return v["ver"] if v else ""

    # ---------------- 公开页
    def public_home(self):
        s = stats()
        v = self.latest_version() or "1.0.0"
        title = setting("site_title", "BNKRN")
        desc = setting("site_desc", "")
        body = ('<div class="hero"><h1>%s</h1>'
                '<div class="lead">%s</div>'
                '<div style="margin-top:16px">'
                '<span class="tag">一机一授权</span>'
                '<span class="tag">自动更新</span>'
                '<span class="tag">6 条内核线</span>'
                '<span class="tag">在线验证</span>'
                '<span class="tag">开箱即用</span></div>'
                '<div style="margin-top:24px"><a class="btn" href="/download">立即下载 v%s</a> '
                '<a class="btn sec" href="/verify">验证授权</a> '
                '<a class="btn sec" href="/changelog">更新记录</a></div>'
                '</div>') % (html.escape(title), html.escape(desc), html.escape(v))

        feats = [
            ("⚡", "内存读写", "精确定位目标进程的内存页，读写一步到位；只读页自动拦下，不会把系统写坏。"),
            ("🛡️", "写保护", "所有写入先过权限校验，未映射和只读区域直接拒绝，附带明确的错误原因。"),
            ("📸", "差异快照", "给一块内存拍个基线，几秒后告诉你哪几页变了，不用整段对比。"),
            ("🔍", "指针反查", "想知道谁在引用这个地址？扫一遍地址空间，把引用点列出来。"),
            ("🎯", "条件断点", "只在命中条件时停下，省掉反复单步的时间。"),
            ("📊", "诊断面板", "每次操作的耗时、成功率、命中数都能看到，出问题不用猜。"),
            ("🕶️", "低调运行", "加载后不在常规列表里露面，日常使用不受打扰。"),
            ("🔒", "安全下发", "模块不随安装包分发，按设备单独下发，换机自动失效。"),
            ("🔄", "自动更新", "启动时检查新版本，有更新直接提示，不用手动找包。"),
            ("🧩", "多内核适配", "Android 12 到 17 的主流内核线全部覆盖，一个工具通吃。"),
            ("🖥️", "在线验证", "卡密或设备编号随时查授权状态，客服不用来回问。"),
            ("📦", "轻量安装", "加载器 37 KB，首次运行自动完成设备登记，几秒钟搞定。"),
        ]
        body += '<div class="card"><h2>功能特性</h2><div class="feat">'
        for ic, name, txt in feats:
            body += ('<div class="it"><div class="ic">%s</div><b>%s</b><span>%s</span></div>'
                     % (ic, html.escape(name), html.escape(txt)))
        body += '</div></div>'

        body += ('<div class="card"><h2>适配系统</h2><div class="kern">'
                 '<div><b>Android 12</b><span>5.10.x</span></div>'
                 '<div><b>Android 13</b><span>5.15.x</span></div>'
                 '<div><b>Android 14</b><span>6.1.x</span></div>'
                 '<div><b>Android 15</b><span>6.6.x</span></div>'
                 '<div><b>Android 16</b><span>6.12.x</span></div>'
                 '<div><b>Android 17</b><span>6.18.x</span></div>'
                 '</div><div class="k" style="margin-top:12px">'
                 '首次运行自动识别系统版本，匹配对应的模块，不用自己挑。</div></div>')

        body += ('<div class="card"><h2>平台数据</h2><div class="grid">'
                 '<div><div class="k">累计设备</div><div class="big">%d</div></div>'
                 '<div><div class="k">当前在线</div><div class="big ok">%d</div></div>'
                 '<div><div class="k">今日新增</div><div class="big">%d</div></div>'
                 '<div><div class="k">最新版本</div><div class="big">%s</div></div>'
                 '</div></div>') % (s["devices"], s["online"], s["today"], html.escape(v))

        body += ('<div class="card"><h2>下载</h2><div class="dl">'
                 '<a class="btn" href="/download">下载加载器 v%s</a>'
                 '<div class="meta">当前版本 %s · 首次运行自动登记设备 · '
                 '<a href="/changelog">查看更新记录</a></div></div></div>') % (
            html.escape(v), html.escape(v))

        faq = [
            ("需要什么前置条件？",
             "手机需要已获取 root 权限。加载器本身只有几十 KB，第一次运行会自动完成设备登记，"
             "之后每次启动都会检查并提示更新。"),
            ("支持哪些机型？",
             "按内核版本适配，不挑品牌：Android 12 / 13 / 14 / 15 / 16 / 17 对应的 5.10、5.15、"
             "6.1、6.6、6.12、6.18 六条内核线都支持，首次运行会自动识别。"),
            ("授权是怎么算的？",
             "一机一授权：每次安装都会绑定当前设备，换机需要重新授权。授权状态可以在「产品验证」"
             "页面用卡密或设备编号随时查询。"),
            ("怎么更新？",
             "直接下载新版加载器覆盖即可，启动时会提示是否有新版本，历史更新在「更新记录」里。"),
            ("装完看不到任何东西？",
             "正常现象 —— 工具默认低调运行，不在常规列表里显示。需要确认状态时用「产品验证」"
             "查一下设备是否已登记。"),
        ]
        body += '<div class="card"><h2>常见问题</h2>'
        for q, a in faq:
            body += ('<details><summary>%s</summary><p>%s</p></details>'
                     % (html.escape(q), html.escape(a)))
        body += '</div>'

        body += ('<foot>%s · 当前版本 %s · <a href="/verify">产品验证</a> · '
                 '<a href="/changelog">更新记录</a></foot>') % (
            html.escape(title), html.escape(v))
        return self.send_html(page(title, body, public=True))

    def public_verify(self):
        body = ('<div class="card"><h1>产品验证</h1>'
                '<div class="sub">输入卡密（BN-XXXXXXXX）或设备序列号 / 指纹片段，查询授权状态。</div>'
                '<form method=post action=/verify style="margin-top:16px">'
                '<div class="row"><div><div class="k">卡密 / 设备标识</div>'
                '<input name=q placeholder="BN-1A2B3C4D 或 设备序列号"></div>'
                '<div style="flex:0"><button>验证</button></div></div></form></div>')
        return self.send_html(page("产品验证", body, public=True))

    def public_changelog(self):
        c = db()
        rows = c.execute("SELECT * FROM versions ORDER BY id DESC LIMIT 50").fetchall()
        c.close()
        body = '<div class="card"><h1>版本更新</h1>'
        if not rows:
            body += '<div class=sub>暂无发布记录</div>'
        for r in rows:
            body += ('<div style="border-top:1px solid var(--line);padding:14px 0">'
                     '<div><b>%s</b> %s <span class="pill">%s</span></div>'
                     '<div class="sub" style="white-space:pre-wrap;margin-top:6px">%s</div>'
                     '<div class="k" style="margin-top:6px">%s · %s 字节 · sha256 %s</div>'
                     '</div>') % (
                html.escape(r["ver"]),
                '<span class="pill ok">最新</span>' if r["latest"] else "",
                fmt_ts(r["created"]), html.escape(r["notes"] or ""),
                "signed", human(r["size"]), (r["sha256"] or "")[:16])
        body += "</div>"
        return self.send_html(page("版本更新", body, public=True))

    def public_download(self):
        c = db()
        v = c.execute("SELECT * FROM versions WHERE latest=1 ORDER BY id DESC LIMIT 1").fetchone()
        c.close()
        if not v or not v["file"]:
            return self.send_html(page("下载", '<div class="card"><h1>下载</h1>'
                                       '<div class=sub>暂无可用版本，请联系管理员。</div></div>',
                                       public=True), 404)
        path = os.path.join(DL_DIR, v["file"])
        return self.send_file(path, v["file"])

    # ---------------- 后台
    def admin_get(self, path, u):
        user = self.admin()
        if path == "/admin/login":
            return self.send_html(page("登录", LOGIN_HTML))
        if not user:
            return self.redirect("/admin/login")

        q = urllib.parse.parse_qs(u.query)
        c = db()

        if path == "/admin":
            s = stats()
            recent = c.execute("SELECT * FROM logs ORDER BY id DESC LIMIT 12").fetchall()
            body = ('<div class="card"><h1>概览</h1><div class="grid">'
                    '<div><div class="k">累计设备</div><div class="big">%d</div></div>'
                    '<div><div class="k">当前在线</div><div class="big ok">%d</div></div>'
                    '<div><div class="k">今日新增</div><div class="big">%d</div></div>'
                    '<div><div class="k">7 日活跃</div><div class="big">%d</div></div>'
                    '<div><div class="k">今日下发</div><div class="big">%d</div></div>'
                    '<div><div class="k">累计下发</div><div class="big">%s</div></div>'
                    '<div><div class="k">卡密</div><div class="big">%d<span class=k> / 已用 %d</span></div></div>'
                    '</div></div>') % (s["devices"], s["online"], s["today"], s["active7"],
                                       s["reqs_today"], human(s["reqs"]),
                                       s["cards"], s["cards_used"])

            body += '<div class="card"><h2>设备型号 TOP 10</h2><table><tr><th>型号</th><th>设备数</th></tr>'
            for r in s["models"]:
                body += "<tr><td>%s</td><td>%d</td></tr>" % (html.escape(r["m"]), r["n"])
            body += "</table></div>"

            body += '<div class="card"><h2>内核版本分布</h2><table><tr><th>内核</th><th>设备数</th></tr>'
            for r in s["kernels"]:
                body += "<tr><td class=mono>%s</td><td>%d</td></tr>" % (html.escape(r["k"]), r["n"])
            body += "</table></div>"

            body += '<div class="card"><h2>系统版本分布</h2><table><tr><th>Android</th><th>设备数</th></tr>'
            for r in s["os"]:
                body += "<tr><td>%s</td><td>%d</td></tr>" % (html.escape(r["o"]), r["n"])
            body += "</table></div>"

            body += ('<div class="card"><h2>最近请求</h2><table><tr><th>时间</th><th>IP</th>'
                     '<th>动作</th><th>详情</th></tr>')
            for r in recent:
                body += ("<tr><td class=mono>%s</td><td class=mono>%s</td><td>%s</td>"
                         "<td class=mono>%s</td></tr>") % (
                    fmt_ts(r["ts"]), html.escape(r["ip"]), html.escape(r["action"]),
                    html.escape(r["detail"]))
            body += "</table></div>"
            c.close()
            return self.send_html(page("概览", body, user))

        if path == "/admin/cards":
            rows = c.execute("SELECT * FROM cards ORDER BY id DESC LIMIT 200").fetchall()
            body = ('<div class="card"><h2>新建卡密</h2>'
                    '<form method=post action=/admin/cards/new><div class="row">'
                    '<div><div class=k>数量</div><input name=n value=1></div>'
                    '<div><div class=k>有效天数</div><input name=days value=30></div>'
                    '<div><div class=k>每卡设备数</div><input name=max_devices value=1></div>'
                    '<div><div class=k>备注</div><input name=note value=""></div>'
                    '<div style="flex:0"><button>生成</button></div></div></form></div>')
            body += ('<div class="card"><h2>卡密列表</h2><table><tr><th>卡密</th><th>天数</th>'
                     '<th>设备上限</th><th>已用</th><th>状态</th><th>备注</th><th>创建</th><th></th></tr>')
            for r in rows:
                act = "disable" if r["status"] == "active" else "enable"
                body += ("<tr><td class=mono>%s</td><td>%s</td><td>%s</td><td>%s</td>"
                         "<td>%s</td><td>%s</td><td class=mono>%s</td>"
                         "<td><form method=post action=/admin/cards/act style='display:inline'>"
                         "<input type=hidden name=code value='%s'><input type=hidden name=act value=%s>"
                         "<button class=gray style='padding:4px 8px'>%s</button></form></td></tr>") % (
                    html.escape(r["code"]), r["days"], r["max_devices"], r["used"],
                    r["status"], html.escape(r["note"] or ""), fmt_ts(r["created"]),
                    html.escape(r["code"]), act, act)
            body += "</table></div>"
            c.close()
            new = q.get("new", [""])[0]
            if new:
                body = ('<div class="card"><h2>新生成的卡密</h2><pre>%s</pre></div>'
                        % html.escape(new)) + body
            return self.send_html(page("卡密", body, user))

        if path == "/admin/devices":
            win = int(setting("online_window", "300") or 300)
            rows = c.execute("SELECT * FROM devices ORDER BY last_seen DESC LIMIT 300").fetchall()
            body = ('<div class="card"><h2>设备</h2><div class=sub>最近 300 台，按最后活跃排序；'
                    '<span class=ok>绿点</span> = %s 分钟内在线</div>'
                    '<table><tr><th></th><th>型号</th><th>Android</th><th>内核</th>'
                    '<th>请求</th><th>状态</th><th>首次</th><th>最近</th><th>指纹哈希</th><th></th></tr>') % (
                setting("online_window", "300"))
            for r in rows:
                act = "block" if r["status"] == "active" else "unblock"
                online = (now() - (r["last_seen"] or 0)) < win
                body += ("<tr><td>%s</td><td>%s<br><span class=k>%s</span></td>"
                         "<td>%s</td><td class=mono>%s</td><td>%s</td>"
                         "<td>%s</td><td class=mono>%s</td><td class=mono>%s</td>"
                         "<td class=mono>%s</td>"
                         "<td><form method=post action=/admin/devices/act style='display:inline'>"
                         "<input type=hidden name=id value=%s><input type=hidden name=act value=%s>"
                         "<button class=gray style='padding:4px 8px'>%s</button></form></td></tr>") % (
                    '<span class=ok>●</span>' if online else '<span class=k>○</span>',
                    html.escape(r["model"] or "未知"), html.escape(r["brand"] or ""),
                    html.escape(r["os"] or "-"), html.escape(r["kver"] or "-"), r["reqs"],
                    r["status"], fmt_ts(r["first_seen"]), fmt_ts(r["last_seen"]),
                    r["fph"], r["id"], act, act)
            body += "</table></div>"
            c.close()
            return self.send_html(page("设备", body, user))

        if path == "/admin/payloads":
            files = sorted(x for x in os.listdir(PAYLOAD_DIR) if x.endswith(".ko"))
            body = ('<div class="card"><h2>上传载荷 (.ko)</h2>'
                    '<form method=post action=/admin/payloads/upload enctype=multipart/form-data>'
                    '<div class="row"><div><div class=k>内核版本 (如 6.1.182)</div>'
                    '<input name=kver placeholder=6.1.182></div>'
                    '<div><div class=k>文件</div><input type=file name=f></div>'
                    '<div style="flex:0"><button>上传</button></div></div></form>'
                    '<div class=k style="margin-top:8px">同名覆盖；加载器按 major.minor 选 patch 最大的一条</div></div>')
            body += ('<div class="card"><h2>已有载荷</h2><table><tr><th>版本</th><th>大小</th>'
                     '<th>SHA256</th><th>时间</th><th></th></tr>')
            for f in files:
                p = os.path.join(PAYLOAD_DIR, f)
                st = os.stat(p)
                dig = hashlib.sha256(read_file(p)).hexdigest()[:16]
                body += ("<tr><td class=mono>%s</td><td>%s</td><td class=mono>%s</td>"
                         "<td class=mono>%s</td><td><form method=post action=/admin/payloads/del "
                         "style='display:inline'><input type=hidden name=kver value='%s'>"
                         "<button class=red style='padding:4px 8px'>删除</button></form></td></tr>") % (
                    f[:-3], human(st.st_size), dig, fmt_ts(int(st.st_mtime)), f[:-3])
            body += "</table></div>"
            c.close()
            return self.send_html(page("载荷", body, user))

        if path == "/admin/versions":
            rows = c.execute("SELECT * FROM versions ORDER BY id DESC LIMIT 100").fetchall()
            body = ('<div class="card"><h2>发布新版本</h2>'
                    '<form method=post action=/admin/versions/upload enctype=multipart/form-data>'
                    '<div class="row"><div style="flex:0 0 130px"><div class=k>版本号</div>'
                    '<input name=ver placeholder=2.0.0></div>'
                    '<div><div class=k>更新说明</div><input name=notes placeholder="修了什么"></div>'
                    '<div><div class=k>加载器文件</div><input type=file name=f></div>'
                    '<div style="flex:0"><button>发布</button></div></div></form>'
                    '<div class=k style="margin-top:8px">发布后 /download 和 /api/v1/version 立即可见</div></div>')
            body += ('<div class="card"><h2>版本记录</h2><table><tr><th>版本</th><th>说明</th>'
                     '<th>大小</th><th>SHA256</th><th>时间</th><th>状态</th><th></th></tr>')
            for r in rows:
                body += ("<tr><td class=mono>%s</td><td>%s</td><td>%s</td><td class=mono>%s</td>"
                         "<td class=mono>%s</td><td>%s</td><td>"
                         "<form method=post action=/admin/versions/act style='display:inline'>"
                         "<input type=hidden name=id value=%s><input type=hidden name=act value=%s>"
                         "<button class=gray style='padding:4px 8px'>%s</button></form></td></tr>") % (
                    html.escape(r["ver"]), html.escape((r["notes"] or "")[:60]),
                    human(r["size"]), (r["sha256"] or "")[:16], fmt_ts(r["created"]),
                    '<span class=ok>最新</span>' if r["latest"] else "历史",
                    r["id"], "unset" if r["latest"] else "set",
                    "取消最新" if r["latest"] else "设为最新")
            body += "</table></div>"
            c.close()
            return self.send_html(page("版本", body, user))

        if path == "/admin/logs":
            rows = c.execute("SELECT * FROM logs ORDER BY id DESC LIMIT 400").fetchall()
            body = '<div class="card"><h2>请求日志</h2><table><tr><th>时间</th><th>IP</th><th>动作</th><th>详情</th></tr>'
            for r in rows:
                body += ("<tr><td class=mono>%s</td><td class=mono>%s</td><td>%s</td>"
                         "<td class=mono>%s</td></tr>") % (
                    fmt_ts(r["ts"]), html.escape(r["ip"]), html.escape(r["action"]),
                    html.escape(r["detail"]))
            body += "</table></div>"
            c.close()
            return self.send_html(page("日志", body, user))

        if path == "/admin/settings":
            items = c.execute("SELECT * FROM settings ORDER BY k").fetchall()
            c.close()
            body = '<div class="card"><h2>设置</h2><form method=post action=/admin/settings>'
            for r in items:
                body += ('<div style="margin-bottom:12px"><div class=k>%s</div>'
                         '<input name="%s" value="%s"></div>') % (
                    html.escape(r["k"]), html.escape(r["k"]), html.escape(r["v"]))
            body += "<button>保存</button></form></div>"
            body += ('<div class="card"><h2>服务器信息</h2><pre>version: %s\n'
                     'payloads: %d 个\nmaster.key: %d 字节\ndl/: %d 个文件</pre></div>') % (
                VER, len([x for x in os.listdir(PAYLOAD_DIR) if x.endswith(".ko")]),
                len(MASTER), len(os.listdir(DL_DIR)))
            return self.send_html(page("设置", body, user))

        c.close()
        return self.send_json({"ok": False, "err": "not found"}, 404)

    # ---------------- 后台 POST
    def admin_post(self, path):
        user = self.admin()
        if path == "/admin/login":
            f = self.form()
            ok = False
            c = db()
            r = c.execute("SELECT * FROM admin WHERE user=?", (f.get("u", ""),)).fetchone()
            if r:
                pw = hashlib.pbkdf2_hmac("sha256", (f.get("p") or "").encode(),
                                         bytes.fromhex(r["salt"]), 120000)
                ok = hmac.compare_digest(hx(pw), r["pw"])
            c.close()
            if ok:
                tok = sign_session(ADMIN_USER, now() + 12 * 3600)
                log(self.ip(), "login", "ok")
                return self.redirect("/admin", "sid=%s; Path=/; HttpOnly; SameSite=Lax; Max-Age=43200" % tok)
            log(self.ip(), "login", "fail user=%s" % f.get("u"))
            return self.send_html(page("登录", LOGIN_HTML.replace(
                "<!--ERR-->", "<div class=bad>账号或密码不对</div>")), 401)

        if path == "/admin/logout":
            return self.redirect("/admin/login", "sid=; Path=/; Max-Age=0")

        if not user:
            return self.redirect("/admin/login")

        c = db()
        if path == "/admin/cards/new":
            f = self.form()
            n = max(1, min(200, int(f.get("n") or 1)))
            days = int(f.get("days") or 30)
            mx = int(f.get("max_devices") or 1)
            codes = []
            for _ in range(n):
                code = "BN-" + secrets.token_hex(4).upper()
                c.execute("INSERT INTO cards(code,note,days,max_devices,created) VALUES(?,?,?,?,?)",
                          (code, f.get("note") or "", days, mx, now()))
                codes.append(code)
            c.commit()
            c.close()
            return self.redirect("/admin/cards?new=" + urllib.parse.quote("\n".join(codes)))
        if path == "/admin/cards/act":
            f = self.form()
            st = "active" if f.get("act") == "enable" else "disabled"
            c.execute("UPDATE cards SET status=? WHERE code=?", (st, f.get("code")))
            c.commit()
            c.close()
            return self.redirect("/admin/cards")
        if path == "/admin/devices/act":
            f = self.form()
            st = "blocked" if f.get("act") == "block" else "active"
            c.execute("UPDATE devices SET status=? WHERE id=?", (st, f.get("id")))
            c.commit()
            c.close()
            return self.redirect("/admin/devices")
        if path in ("/admin/payloads/upload", "/admin/versions/upload"):
            raw = self.body()
            m = re.search(r'boundary="?([^";]+)"?', self.headers.get("Content-Type", ""))
            if not m:
                c.close()
                return self.send_json({"ok": False, "err": "need multipart"}, 400)
            parts = raw.split(b"--" + m.group(1).encode())
            fields, filedata, fname = {}, b"", ""
            for p in parts:
                nm = re.search(rb'name="([^"]+)"', p)
                if not nm:
                    continue
                key = nm.group(1).decode()
                payload = p.split(b"\r\n\r\n", 1)[-1].rsplit(b"\r\n", 1)[0]
                if key == "f":
                    filedata = payload
                    fn = re.search(rb'filename="([^"]*)"', p)
                    fname = fn.group(1).decode() if fn else ""
                else:
                    fields[key] = payload.decode("utf-8", "replace").strip()
            if path == "/admin/payloads/upload":
                kver = fields.get("kver", "")
                if not re.fullmatch(r"\d+\.\d+(\.\d+)?", kver or "") or not filedata:
                    c.close()
                    return self.send_html(page("载荷", "<div class=card><div class=bad>"
                                               "版本号或文件不对</div></div>", user), 400)
                with open(os.path.join(PAYLOAD_DIR, kver + ".ko"), "wb") as f:
                    f.write(filedata)
                log(self.ip(), "upload", "payload %s %d bytes" % (kver, len(filedata)))
                c.close()
                return self.redirect("/admin/payloads")
            # 版本发布
            ver = fields.get("ver", "")
            if not re.fullmatch(r"[\w.\-+]{2,32}", ver or "") or not filedata:
                c.close()
                return self.send_html(page("版本", "<div class=card><div class=bad>"
                                           "版本号或文件不对</div></div>", user), 400)
            fn = re.sub(r"[^\w.\-]", "_", fname or ("bnkrn-%s" % ver))
            with open(os.path.join(DL_DIR, fn), "wb") as f:
                f.write(filedata)
            c.execute("UPDATE versions SET latest=0")
            c.execute("INSERT INTO versions(ver,notes,file,sha256,size,created,latest) "
                      "VALUES(?,?,?,?,?,?,1)",
                      (ver, fields.get("notes", ""), fn,
                       hashlib.sha256(filedata).hexdigest(), len(filedata), now()))
            c.commit()
            log(self.ip(), "version", "%s %s %d bytes" % (ver, fn, len(filedata)))
            c.close()
            return self.redirect("/admin/versions")
        if path == "/admin/versions/act":
            f = self.form()
            try:
                rid = int(f.get("id") or 0)
            except ValueError:
                rid = 0
            if f.get("act") == "set":
                c.execute("UPDATE versions SET latest=0")
                c.execute("UPDATE versions SET latest=1 WHERE id=?", (rid,))
            else:
                c.execute("UPDATE versions SET latest=0 WHERE id=?", (rid,))
            c.commit()
            c.close()
            return self.redirect("/admin/versions")
        if path == "/admin/payloads/del":
            f = self.form()
            p = os.path.join(PAYLOAD_DIR, (f.get("kver") or "") + ".ko")
            if os.path.isfile(p):
                os.remove(p)
                log(self.ip(), "payload-del", f.get("kver"))
            c.close()
            return self.redirect("/admin/payloads")
        if path == "/admin/settings":
            for k, v in self.form().items():
                c.execute("INSERT INTO settings(k,v) VALUES(?,?) "
                          "ON CONFLICT(k) DO UPDATE SET v=excluded.v", (k, v))
            c.commit()
            c.close()
            return self.redirect("/admin/settings")
        c.close()
        self.send_json({"ok": False, "err": "not found"}, 404)

    def log_message(self, fmt, *args):
        sys.stderr.write("%s %s\n" % (time.strftime("%H:%M:%S"), fmt % args))


LOGIN_HTML = """
<div class="card" style="max-width:380px;margin:80px auto">
<h1>BNKRN 控制台</h1>
<!--ERR-->
<form method=post action=/admin/login style="margin-top:16px">
<div style="margin-bottom:10px"><div class=k>账号</div><input name=u autofocus></div>
<div style="margin-bottom:16px"><div class=k>密码</div><input name=p type=password></div>
<button style="width:100%">登录</button></form></div>
"""


def main():
    for path, size in ((MASTER_PATH, 32), (SECRET_PATH, 32)):
        if not os.path.exists(path):
            with open(path, "wb") as f:
                f.write(secrets.token_bytes(size))
            os.chmod(path, 0o600)
    init_db()
    global MASTER, SECRET
    MASTER = read_file(MASTER_PATH)
    SECRET = read_file(SECRET_PATH)
    srv = ThreadingHTTPServer(("127.0.0.1", PORT), H)
    srv.daemon_threads = True
    print("bnkrn server v%s on 127.0.0.1:%d" % (VER, PORT), flush=True)
    srv.serve_forever()


if __name__ == "__main__":
    main()
