"""Build a signed Android APK that opens a website full-screen (RelayHub web app).

Runs on any Windows PC without Java or the Android SDK. The compiled app code
(classes.dex), aapt2.exe and the framework resource table are prepared once by
build_template.py and bundled in apk_template/. Here we only:
  1. make launcher icons (Pillow),
  2. link the manifest + icons + assets/config.json with aapt2,
  3. add classes.dex, zip-align, and sign with APK Signature Scheme v2.
The signing key is created once per PC in %APPDATA%\\RelayHubFlasher so later
builds of the same app install as updates.
"""
from __future__ import annotations

import datetime
import hashlib
import http.server
import json
import os
import re
import secrets
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import zipfile
import zlib
from xml.sax.saxutils import escape

_HERE = getattr(sys, "_MEIPASS", os.path.dirname(os.path.abspath(__file__)))
TEMPLATE = os.path.join(_HERE, "apk_template")
KEY_DIR = os.path.join(os.environ.get("APPDATA", os.path.expanduser("~")), "RelayHubFlasher")
ICON_SIZES = {"mdpi": 48, "hdpi": 72, "xhdpi": 96, "xxhdpi": 144, "xxxhdpi": 192}
MIN_SDK, TARGET_SDK = 24, 35


def available() -> bool:
    return all(os.path.isfile(os.path.join(TEMPLATE, f)) for f in ("classes.dex", "aapt2.exe", "framework.apk", "AndroidManifest.xml", "icon.png"))


def package_for(url: str) -> str:
    host = re.sub(r"^https?://", "", url).split("/")[0].split(":")[0].lower()
    parts = [re.sub(r"[^a-z0-9_]", "_", p) for p in reversed(host.split(".")) if p]
    parts = [("a" + p if p[0].isdigit() else p) for p in parts if p] or ["site"]
    return "com.relayhub.web." + "_".join(parts)[:60]


_KEYWORDS = {"abstract", "assert", "boolean", "break", "byte", "case", "catch", "char", "class", "const", "continue", "default",
             "do", "double", "else", "enum", "extends", "final", "finally", "float", "for", "goto", "if", "implements", "import",
             "instanceof", "int", "interface", "long", "native", "new", "package", "private", "protected", "public", "return",
             "short", "static", "strictfp", "super", "switch", "synchronized", "this", "throw", "throws", "transient", "try",
             "void", "volatile", "while", "true", "false", "null"}


def valid_package(p: str) -> bool:
    if len(p) > 100 or not re.match(r"^[a-z][a-z0-9_]*(\.[a-z][a-z0-9_]*)+$", p):
        return False
    return not any(seg in _KEYWORDS for seg in p.split("."))


# ---------------------------------------------------------------- icons

def make_icons(src: str | None, res_dir: str) -> None:
    from PIL import Image
    img = Image.open(src or os.path.join(TEMPLATE, "icon.png")).convert("RGBA")
    w, h = img.size
    s = min(w, h)
    img = img.crop(((w - s) // 2, (h - s) // 2, (w - s) // 2 + s, (h - s) // 2 + s))
    for dens, px in ICON_SIZES.items():
        d = os.path.join(res_dir, f"mipmap-{dens}")
        os.makedirs(d, exist_ok=True)
        img.resize((px, px), Image.LANCZOS).save(os.path.join(d, "ic_launcher.png"), optimize=True)


# ---------------------------------------------------------------- zip writer (aligned)

def write_aligned_zip(path: str, entries: list[tuple[str, bytes]]) -> None:
    """Uncompressed entries (resources.arsc, PNG) are 4-byte aligned like zipalign does."""
    stored = lambda n: n == "resources.arsc" or n.endswith(".png") or n.endswith(".webp")  # noqa: E731
    cd = bytearray()
    with open(path, "wb") as f:
        for name, data in entries:
            nb = name.encode("utf-8")
            crc = zlib.crc32(data) & 0xFFFFFFFF
            if stored(name):
                method, body = 0, data
            else:
                c = zlib.compressobj(9, zlib.DEFLATED, -15)
                method, body = 8, c.compress(data) + c.flush()
            off = f.tell()
            extra = b""
            if method == 0:
                # 0xD935 = Android alignment extra field: id, size, alignment(2) + zero padding
                base = off + 30 + len(nb) + 6
                pad = (-base) % 4
                extra = struct.pack("<HHH", 0xD935, 2 + pad, 4) + b"\0" * pad
            f.write(struct.pack("<IHHHHHIIIHH", 0x04034B50, 20, 0x0800, method, 0, 0x21, crc, len(body), len(data), len(nb), len(extra)))
            f.write(nb + extra + body)
            cd += struct.pack("<IHHHHHHIIIHHHHHII", 0x02014B50, 20, 20, 0x0800, method, 0, 0x21, crc, len(body), len(data),
                              len(nb), 0, 0, 0, 0, 0, off) + nb
        cd_off = f.tell()
        f.write(cd)
        f.write(struct.pack("<IHHHHIIH", 0x06054B50, 0, 0, len(entries), len(entries), len(cd), cd_off, 0))


# ---------------------------------------------------------------- APK Signature Scheme v2

def _lp(b: bytes) -> bytes:
    return struct.pack("<I", len(b)) + b


def _chunk_digest(sections: list[bytes]) -> bytes:
    chunks = []
    for sec in sections:
        for i in range(0, len(sec), 1 << 20):
            c = sec[i:i + (1 << 20)]
            chunks.append(hashlib.sha256(b"\xa5" + struct.pack("<I", len(c)) + c).digest())
    return hashlib.sha256(b"\x5a" + struct.pack("<I", len(chunks)) + b"".join(chunks)).digest()


def load_or_create_key():
    from cryptography import x509
    from cryptography.hazmat.primitives import hashes, serialization
    from cryptography.hazmat.primitives.asymmetric import rsa
    from cryptography.x509.oid import NameOID
    os.makedirs(KEY_DIR, exist_ok=True)
    kp, cp = os.path.join(KEY_DIR, "apk-signing-key.pem"), os.path.join(KEY_DIR, "apk-signing-cert.der")
    if os.path.isfile(kp) and os.path.isfile(cp):
        with open(kp, "rb") as f:
            key = serialization.load_pem_private_key(f.read(), None)
        with open(cp, "rb") as f:
            return key, f.read()
    key = rsa.generate_private_key(public_exponent=65537, key_size=2048)
    name = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, "RelayHub App"), x509.NameAttribute(NameOID.ORGANIZATION_NAME, "RelayHub")])
    now = datetime.datetime.now(datetime.timezone.utc)
    cert = (x509.CertificateBuilder().subject_name(name).issuer_name(name).public_key(key.public_key())
            .serial_number(x509.random_serial_number()).not_valid_before(now - datetime.timedelta(days=1))
            .not_valid_after(now + datetime.timedelta(days=365 * 30)).sign(key, hashes.SHA256()))
    der = cert.public_bytes(serialization.Encoding.DER)
    with open(kp, "wb") as f:
        f.write(key.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8, serialization.NoEncryption()))
    with open(cp, "wb") as f:
        f.write(der)
    return key, der


def sign_v2(unsigned: str, out: str) -> None:
    from cryptography.hazmat.primitives import hashes, serialization
    from cryptography.hazmat.primitives.asymmetric import padding
    key, cert_der = load_or_create_key()
    data = open(unsigned, "rb").read()
    eocd = data.rfind(b"PK\x05\x06")
    if eocd < 0 or len(data) - eocd != 22:
        raise ValueError("unexpected zip layout")
    cd_size, cd_off = struct.unpack("<II", data[eocd + 12:eocd + 20])
    entries, cdir, eocd_b = data[:cd_off], data[cd_off:cd_off + cd_size], data[eocd:]

    algo = 0x0103  # RSASSA-PKCS1-v1_5 with SHA2-256
    digest = _chunk_digest([entries, cdir, eocd_b])
    signed_data = (_lp(_lp(struct.pack("<I", algo) + _lp(digest)))
                   + _lp(_lp(cert_der))
                   + _lp(b""))
    sig = key.sign(signed_data, padding.PKCS1v15(), hashes.SHA256())
    pub = key.public_key().public_bytes(serialization.Encoding.DER, serialization.PublicFormat.SubjectPublicKeyInfo)
    signer = _lp(signed_data) + _lp(_lp(struct.pack("<I", algo) + _lp(sig))) + _lp(pub)
    value = _lp(_lp(signer))
    pair = struct.pack("<QI", 4 + len(value), 0x7109871A) + value
    size = len(pair) + 8 + 16
    block = struct.pack("<Q", size) + pair + struct.pack("<Q", size) + b"APK Sig Block 42"

    new_eocd = bytearray(eocd_b)
    struct.pack_into("<I", new_eocd, 16, cd_off + len(block))
    with open(out, "wb") as f:
        f.write(entries + block + cdir + bytes(new_eocd))


# ---------------------------------------------------------------- build

def _run(cmd: list[str]) -> None:
    flags = 0x08000000 if os.name == "nt" else 0  # CREATE_NO_WINDOW
    r = subprocess.run(cmd, capture_output=True, text=True, creationflags=flags)
    if r.returncode != 0:
        raise RuntimeError(f"{os.path.basename(cmd[0])} failed: {(r.stderr or r.stdout).strip()[-800:]}")


def build_apk(url: str, name: str, package: str, icon: str | None, version_code: int, out_path: str, log=print, progress=lambda p: None) -> str:
    if not available():
        raise RuntimeError("APK template missing from this build")
    aapt2 = os.path.join(TEMPLATE, "aapt2.exe")
    with tempfile.TemporaryDirectory(prefix="rh-apk-") as tmp:
        res, assets = os.path.join(tmp, "res"), os.path.join(tmp, "assets")
        os.makedirs(assets)
        log("1/4 icons")
        make_icons(icon, res)
        with open(os.path.join(assets, "config.json"), "w", encoding="utf-8") as f:
            json.dump({"url": url, "name": name}, f, ensure_ascii=False)
        progress(20)
        manifest = open(os.path.join(TEMPLATE, "AndroidManifest.xml"), encoding="utf-8").read()
        manifest = (manifest.replace("{{PACKAGE}}", package).replace("{{LABEL}}", escape(name, {'"': "&quot;"}))
                    .replace("{{VERSION_CODE}}", str(version_code)).replace("{{VERSION_NAME}}", f"1.{version_code}")
                    .replace("{{CLEARTEXT}}", "true" if url.startswith("http://") else "false"))
        mpath = os.path.join(tmp, "AndroidManifest.xml")
        with open(mpath, "w", encoding="utf-8") as f:
            f.write(manifest)
        log("2/4 aapt2 compile + link")
        _run([aapt2, "compile", "--dir", res, "-o", os.path.join(tmp, "res.zip")])
        base = os.path.join(tmp, "base.apk")
        _run([aapt2, "link", "-I", os.path.join(TEMPLATE, "framework.apk"), "--manifest", mpath, "-A", assets,
              "--min-sdk-version", str(MIN_SDK), "--target-sdk-version", str(TARGET_SDK), "-o", base, os.path.join(tmp, "res.zip")])
        progress(55)
        log("3/4 classes.dex + zipalign")
        with zipfile.ZipFile(base) as z:
            entries = [(i.filename, z.read(i)) for i in z.infolist() if not i.is_dir()]
        entries.insert(1, ("classes.dex", open(os.path.join(TEMPLATE, "classes.dex"), "rb").read()))
        unsigned = os.path.join(tmp, "unsigned.apk")
        write_aligned_zip(unsigned, entries)
        progress(75)
        log("4/4 sign (APK Signature Scheme v2)")
        sign_v2(unsigned, out_path + ".tmp")
        os.replace(out_path + ".tmp", out_path)
        progress(100)
    return out_path


# ---------------------------------------------------------------- QR + LAN download

def qr_matrix(text: str) -> list[list[bool]]:
    import qrcode
    q = qrcode.QRCode(border=0, error_correction=qrcode.constants.ERROR_CORRECT_M)
    q.add_data(text)
    q.make(fit=True)
    return q.get_matrix()


def lan_ip() -> str:
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        s.connect(("10.255.255.255", 1))  # no packet is sent; picks the LAN interface
        return s.getsockname()[0]
    except OSError:
        return "127.0.0.1"
    finally:
        s.close()


class LanServer:
    """Serves only explicitly shared files, under an unguessable path, on the local network."""

    def __init__(self, port: int = 8765):
        files: dict[str, str] = {}
        self.files = files

        class H(http.server.BaseHTTPRequestHandler):
            def do_GET(self):  # noqa: N802
                p = files.get(self.path)
                if not p or not os.path.isfile(p):
                    self.send_error(404)
                    return
                with open(p, "rb") as f:
                    body = f.read()
                self.send_response(200)
                self.send_header("Content-Type", "application/vnd.android.package-archive")
                self.send_header("Content-Disposition", f'attachment; filename="{os.path.basename(p)}"')
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)

            def log_message(self, *a):
                pass

        for p in (port, 0):
            try:
                self.httpd = http.server.ThreadingHTTPServer(("0.0.0.0", p), H)
                break
            except OSError:
                if p == 0:
                    raise
        threading.Thread(target=self.httpd.serve_forever, daemon=True).start()

    def share(self, path: str) -> str:
        token = secrets.token_urlsafe(6)
        name = re.sub(r"[^A-Za-z0-9._-]", "_", os.path.basename(path))
        key = f"/{token}/{name}"
        self.files[key] = path
        return f"http://{lan_ip()}:{self.httpd.server_address[1]}{key}"

    def stop(self):
        try:
            self.httpd.shutdown()
        except Exception:
            pass


def copy_template_from(src: str) -> None:  # used by build_template.py
    os.makedirs(TEMPLATE, exist_ok=True)
    for f in os.listdir(src):
        shutil.copy2(os.path.join(src, f), TEMPLATE)
