"""RelayHub Flasher – one-window tool to flash and set up RelayHub ESP32 boards.

ESP32 : detect chip -> flash firmware -> write hotspot / Wi-Fi / cloud settings
        over USB serial -> reboot -> confirm it joined Wi-Fi and the broker.
Arduino (Uno / Nano, ATmega328P) : upload any compiled .hex over USB (STK500/Optiboot).

Packaged as a single Windows EXE by build_exe.ps1 (PyInstaller).
"""
from __future__ import annotations

import json
import os
import queue
import re
import sys
import threading
import time
import tkinter as tk
import traceback
import webbrowser
from tkinter import filedialog, messagebox, ttk

import serial
from serial.tools import list_ports

APP_NAME = "RelayHub Flasher"
APP_VERSION = "1.0.0"
DEVICE_ID_RE = re.compile(r"^[a-z0-9][a-z0-9-]{2,31}$")


# ---------------------------------------------------------------- resources

def resource(rel: str) -> str:
    base = getattr(sys, "_MEIPASS", os.path.dirname(os.path.abspath(__file__)))
    return os.path.join(base, rel)


def load_manifest() -> dict | None:
    """Bundled firmware description written by build_exe.ps1."""
    try:
        with open(resource(os.path.join("firmware_bin", "manifest.json")), encoding="utf-8") as f:
            m = json.load(f)
        for p in m["parts"]:
            p["path"] = resource(os.path.join("firmware_bin", p["file"]))
            if not os.path.isfile(p["path"]):
                return None
        return m
    except Exception:
        return None


SETTINGS_FILE = os.path.join(os.environ.get("APPDATA", os.path.expanduser("~")), "RelayHubFlasher", "settings.json")
REMEMBER = ("apssid", "webuser", "ssid", "dev", "broker", "hex_path", "uno_board", "lang",
            "app_url", "app_name", "app_icon", "app_pkg", "app_versions")  # passwords are never saved


def load_settings() -> dict:
    try:
        with open(SETTINGS_FILE, encoding="utf-8") as f:
            return json.load(f)
    except Exception:
        return {}


def save_settings(d: dict) -> None:
    try:
        os.makedirs(os.path.dirname(SETTINGS_FILE), exist_ok=True)
        with open(SETTINGS_FILE, "w", encoding="utf-8") as f:
            json.dump({k: d[k] for k in REMEMBER if k in d}, f, indent=2)
    except Exception:
        pass


# ---------------------------------------------------------------- USB board identification

USB_IDS = {
    (0x2341, 0x0043): "Arduino Uno", (0x2341, 0x0001): "Arduino Uno", (0x2A03, 0x0043): "Arduino Uno",
    (0x2341, 0x0243): "Arduino Uno", (0x2341, 0x0042): "Arduino Mega 2560", (0x2341, 0x0010): "Arduino Mega 2560",
    (0x2341, 0x8036): "Arduino Leonardo", (0x2341, 0x0036): "Arduino Leonardo", (0x2341, 0x8037): "Arduino Micro",
    (0x2341, 0x0058): "Arduino Nano Every", (0x2341, 0x0069): "Arduino Uno R4",
    (0x10C4, 0xEA60): "CP210x USB-serial (usually an ESP32 DevKit)",
    (0x1A86, 0x7523): "CH340 USB-serial (ESP32 or Arduino clone)",
    (0x1A86, 0x55D4): "CH9102 USB-serial (usually an ESP32)",
    (0x0403, 0x6001): "FTDI USB-serial", (0x0403, 0x6015): "FTDI USB-serial",
}


def usb_name(p) -> str:
    if p.vid is None:
        return p.description or "serial port"
    if p.vid == 0x303A:
        return "Espressif native USB (ESP32-S2/S3/C3/C6)"
    return USB_IDS.get((p.vid, p.pid), p.description or f"USB {p.vid:04X}:{p.pid:04X}")


def is_official_arduino(p) -> bool:
    return p.vid in (0x2341, 0x2A03)


def list_serial_ports():
    ports = [p for p in list_ports.comports() if p.vid is not None]  # skip legacy COM1 etc.
    return sorted(ports, key=lambda p: p.device)


# ---------------------------------------------------------------- esptool glue

from esptool.cmds import (attach_flash, detect_chip, detect_flash_size,  # noqa: E402
                          erase_flash, reset_chip, run_stub, write_flash)
from esptool.logger import TemplateLogger, log  # noqa: E402


class GuiLog(TemplateLogger):
    """Routes esptool output and progress into the GUI queue."""

    def __init__(self, post):
        self.post = post

    def print(self, *args, **kwargs):
        msg = " ".join(str(a) for a in args).strip()
        if msg:
            self.post("log", msg)

    def note(self, message):
        self.post("log", "Note: " + message)

    def warning(self, message):
        self.post("log", "Warning: " + message)

    def error(self, message):
        self.post("log", "Error: " + message)

    def stage(self, finish=False):
        pass

    def progress_bar(self, cur_iter, total_iters, prefix="", suffix="", bar_length=30):
        if total_iters:
            self.post("progress", 100.0 * cur_iter / total_iters)

    def set_verbosity(self, verbosity):
        pass


def fmt_mac(m) -> str:
    if isinstance(m, (bytes, bytearray, tuple, list)):
        return ":".join(f"{b:02X}" for b in m)
    return str(m)


def esp_connect(port: str, attempts: int = 4):
    esp = detect_chip(port, baud=115200, connect_attempts=attempts)
    return esp


def esp_describe(esp) -> dict:
    info = {"chip": esp.CHIP_NAME}
    for key, fn in (("desc", "get_chip_description"), ("features", "get_chip_features")):
        try:
            v = getattr(esp, fn)()
            info[key] = ", ".join(v) if isinstance(v, (list, tuple)) else v
        except Exception:
            pass
    try:
        info["mac"] = fmt_mac(esp.read_mac())
    except Exception:
        pass
    return info


def esp_close(esp):
    try:
        esp._port.close()
    except Exception:
        pass


# ---------------------------------------------------------------- RelayHub serial console

class Console:
    """Talks to the RelayHub firmware's serial console (115200 baud, line based)."""

    def __init__(self, port: str, on_line):
        self.on_line = on_line
        self.ser = serial.Serial()
        self.ser.port, self.ser.baudrate, self.ser.timeout = port, 115200, 0.05
        self.ser.dtr = False  # do not hold the ESP32 in reset / bootloader
        self.ser.rts = False
        self.ser.open()
        self.buf = b""

    def close(self):
        try:
            self.ser.close()
        except Exception:
            pass

    def _lines(self):
        data = self.ser.read(4096)
        if data:
            self.buf += data
        while b"\n" in self.buf:
            raw, self.buf = self.buf.split(b"\n", 1)
            line = raw.decode("utf-8", "replace").strip("\r ")
            if line:
                self.on_line(line)
                yield line

    def reset_run(self):
        """Pulse EN (RTS) with IO0 high (DTR off) so the ESP32 boots the app, not the download mode."""
        self.ser.dtr = False
        self.ser.rts = True
        time.sleep(0.15)
        self.ser.rts = False
        self.ser.dtr = False
        self.buf = b""

    def send(self, text: str):
        self.ser.write((text + "\n").encode("utf-8"))
        self.ser.flush()

    def wait(self, pred, timeout: float):
        end = time.time() + timeout
        while time.time() < end:
            for line in self._lines():
                r = pred(line)
                if r:
                    return line
        return None

    def ask(self, cmd: str, prefix: str, timeout: float = 4.0, retries: int = 1):
        for _ in range(retries):
            self.send(cmd)
            line = self.wait(lambda l: l.startswith(prefix) or l.startswith("ERR"), timeout)
            if line:
                return line
        return None

    def info(self, timeout: float = 15.0) -> dict | None:
        """Send INFO until the firmware answers (it may still be booting)."""
        end = time.time() + timeout
        while time.time() < end:
            line = self.ask("INFO", "INFO ", 1.2)
            if line and line.startswith("INFO "):
                try:
                    return json.loads(line[5:])
                except ValueError:
                    pass
        return None

    def set_value(self, key: str, value: str) -> str | None:
        """Exact (hex-encoded) write. Returns None on success or the error text."""
        line = self.ask(f"SETX {key} {value.encode('utf-8').hex()}".rstrip(), "OK", 3.0, 2)
        if not line:
            return "no answer from device"
        return None if line.startswith("OK") else line[4:]


# ---------------------------------------------------------------- Arduino (STK500v1 / Optiboot)

class Stk500Error(Exception):
    pass


UNO_BOARDS = {
    "Arduino Uno / Nano (new bootloader) – 115200": 115200,
    "Arduino Nano (old bootloader) / Pro Mini – 57600": 57600,
}
SIGNATURES = {b"\x1e\x95\x0f": "ATmega328P", b"\x1e\x95\x14": "ATmega328", b"\x1e\x94\x0b": "ATmega168P", b"\x1e\x94\x06": "ATmega168"}


class Stk500:
    OK, INSYNC, EOP = 0x10, 0x14, 0x20

    def __init__(self, port: str, baud: int):
        self.ser = serial.Serial(port, baud, timeout=0.3)

    def close(self):
        try:
            self.ser.close()
        except Exception:
            pass

    def reset(self):
        # Pulse DTR/RTS: the Arduino auto-reset capacitor turns this into a reset pulse.
        self.ser.dtr = False
        self.ser.rts = False
        time.sleep(0.25)
        self.ser.dtr = True
        self.ser.rts = True
        time.sleep(0.05)
        self.ser.reset_input_buffer()

    def _cmd(self, data: bytes, reply_len: int = 0) -> bytes:
        self.ser.write(data + bytes([self.EOP]))
        r = self.ser.read(1)
        if r != bytes([self.INSYNC]):
            raise Stk500Error(f"not in sync (got {r.hex() or 'nothing'})")
        body = self.ser.read(reply_len) if reply_len else b""
        if len(body) != reply_len or self.ser.read(1) != bytes([self.OK]):
            raise Stk500Error("bad reply")
        return body

    def sync(self) -> bool:
        for _ in range(3):
            self.reset()
            for _ in range(8):
                try:
                    self.ser.reset_input_buffer()
                    self._cmd(b"\x30")
                    return True
                except Stk500Error:
                    time.sleep(0.05)
        return False

    def signature(self) -> bytes:
        return self._cmd(b"\x75", 3)

    def load_address(self, byte_addr: int):
        w = byte_addr // 2
        self._cmd(bytes([0x55, w & 0xFF, (w >> 8) & 0xFF]))

    def write_page(self, data: bytes):
        n = len(data)
        self._cmd(bytes([0x64, n >> 8, n & 0xFF, ord("F")]) + data)

    def read_page(self, n: int) -> bytes:
        return self._cmd(bytes([0x74, n >> 8, n & 0xFF, ord("F")]), n)

    def enter(self):
        self._cmd(b"\x50")

    def leave(self):
        try:
            self._cmd(b"\x51")
        except Stk500Error:
            pass


def probe_arduino(port: str) -> str | None:
    for baud in (115200, 57600):
        try:
            s = Stk500(port, baud)
        except serial.SerialException:
            return None
        try:
            if s.sync():
                sig = s.signature()
                s.leave()
                return f"{SIGNATURES.get(sig, 'AVR ' + sig.hex())} with Arduino bootloader @ {baud} baud"
        except Stk500Error:
            pass
        finally:
            s.close()
    return None


# ---------------------------------------------------------------- GUI

import apkbuilder  # noqa: E402
import drivers  # noqa: E402
import i18n  # noqa: E402
from i18n import T  # noqa: E402

OFF_APP, OFF_FULL = "0x10000 (app)", "0x0 (full image)"


class App(tk.Tk):
    def __init__(self):
        super().__init__()
        self.title(f"{APP_NAME} {APP_VERSION}")
        self.geometry("1040x860")
        self.minsize(920, 720)
        self.q: queue.Queue = queue.Queue()
        self.busy = False
        self.monitor: Console | None = None
        self.manifest = load_manifest()
        self.settings = load_settings()
        self.known_ports: set[str] = set()
        self.chip_ok = False
        self.server: apkbuilder.LanServer | None = None
        self.last_apk: str | None = None
        self._drv_checked = 0.0
        i18n.set_lang(self.settings.get("lang") or i18n.system_lang())
        log.set_logger(GuiLog(self.post))
        self._make_vars()
        self._style()
        self._build()
        self.refresh_ports(auto=False)
        self.after(50, self._pump)
        self.after(1500, self._watch_ports)
        self.protocol("WM_DELETE_WINDOW", self._quit)

    # ---------- state that survives a language switch
    def _make_vars(self):
        st = self.settings
        self.v = {k: tk.StringVar(value=st.get(k, "")) for k in ("apssid", "ssid", "dev", "broker")}
        for k in ("appw", "pass", "mqttpass"):
            self.v[k] = tk.StringVar()
        self.v["webuser"] = tk.StringVar(value=st.get("webuser") or "admin")   # setup-page login, default admin / admin
        self.v["webpass"] = tk.StringVar(value="admin")
        if not self.v["broker"].get() and self.manifest:
            self.v["broker"].set(self.manifest.get("broker", ""))
        self.port_var = tk.StringVar()
        self.board_var = tk.StringVar(value=T("plug_in"))
        self.status_var = tk.StringVar(value=T("ready"))
        self.lang_var = tk.StringVar()
        self.do_flash = tk.BooleanVar(value=True)
        self.do_erase = tk.BooleanVar(value=False)
        self.fw_choice = tk.StringVar(value="bundled" if self.manifest else "custom")
        self.custom_bin = tk.StringVar()
        self.custom_off = tk.StringVar(value=OFF_APP)
        self.uno_board = tk.StringVar(value=st.get("uno_board") if st.get("uno_board") in UNO_BOARDS else next(iter(UNO_BOARDS)))
        self.hex_path = tk.StringVar(value=st.get("hex_path", ""))
        self.uno_verify = tk.BooleanVar(value=True)
        self.mon_in = tk.StringVar()
        host = re.match(r"^mqtts?://([^:/]+)", self.v["broker"].get())
        self.app_url = tk.StringVar(value=st.get("app_url") or (f"https://{host.group(1)}" if host else "https://"))
        self.app_name = tk.StringVar(value=st.get("app_name") or "RelayHub")
        self.app_icon = tk.StringVar(value=st.get("app_icon", ""))
        self.app_pkg = tk.StringVar(value=st.get("app_pkg", ""))

    def _style(self):
        s = ttk.Style(self)
        try:
            s.theme_use("clam")
        except tk.TclError:
            pass
        f = i18n.font()
        self.option_add("*Font", (f, 10))
        s.configure(".", font=(f, 10))
        s.configure("TLabel", padding=(0, 2))
        s.configure("H.TLabel", font=(f, 11, "bold"))
        s.configure("Hint.TLabel", foreground="#6b7280", font=(f, 9))
        s.configure("Board.TLabel", font=(f, 10, "bold"), foreground="#047857")
        s.configure("Big.TButton", font=(f, 11, "bold"), padding=(16, 8))
        s.configure("TLabelframe.Label", font=(f, 10, "bold"))
        s.configure("TNotebook.Tab", font=(f, 10), padding=(10, 4))

    def _build(self):
        anchor = "e" if i18n.is_rtl() else "w"
        self.anchor = anchor
        top = ttk.Frame(self, padding=(12, 10, 12, 4))
        top.pack(fill="x")
        ttk.Label(top, text=T("port")).pack(side="left")
        self.port_cb = ttk.Combobox(top, textvariable=self.port_var, width=50, state="readonly")
        self.port_cb.pack(side="left", padx=6)
        ttk.Button(top, text=T("refresh"), command=lambda: self.refresh_ports(auto=False)).pack(side="left")
        ttk.Button(top, text=T("detect"), command=self.detect).pack(side="left", padx=6)
        langs = i18n.languages()
        self._lang_codes = {label: code for code, label in langs}
        cur = next(label for code, label in langs if code == i18n.lang())
        self.lang_var.set(cur)
        lc = ttk.Combobox(top, textvariable=self.lang_var, values=[l for _, l in langs], state="readonly", width=24)
        lc.pack(side="right")
        lc.bind("<<ComboboxSelected>>", lambda _: self.set_language(self._lang_codes[self.lang_var.get()]))
        ttk.Label(top, text="🌐 " + T("language")).pack(side="right", padx=4)
        ttk.Label(self, textvariable=self.board_var, style="Board.TLabel", padding=(14, 0, 12, 4), wraplength=1000, anchor=anchor).pack(fill="x")

        nb = ttk.Notebook(self)
        nb.pack(fill="x", padx=12, pady=4)
        self.nb = nb
        nb.add(self._esp_tab(nb), text=f"  {T('tab_esp')}  ")
        nb.add(self._tools_tab(nb), text=f"  {T('tab_tools')}  ")
        nb.add(self._app_tab(nb), text=f"  📱 {T('tab_app')}  ")
        nb.add(self._uno_tab(nb), text=f"  {T('tab_uno')}  ")
        nb.add(self._monitor_tab(nb), text=f"  {T('tab_monitor')}  ")

        bottom = ttk.Frame(self, padding=(12, 0, 12, 10))
        bottom.pack(fill="both", expand=True)
        bar = ttk.Frame(bottom)
        bar.pack(fill="x", pady=(4, 2))
        ttk.Label(bar, textvariable=self.status_var).pack(side="left")
        ttk.Button(bar, text=T("copy_log"), command=self.copy_log).pack(side="right")
        ttk.Button(bar, text=T("clear"), command=lambda: self.log_txt.delete("1.0", "end")).pack(side="right", padx=4)
        self.progress = ttk.Progressbar(bottom, mode="determinate", maximum=100)
        self.progress.pack(fill="x", pady=2)
        self.log_txt = tk.Text(bottom, height=7, wrap="word", font=("Consolas", 9), bg="#0f172a", fg="#e2e8f0", insertbackground="#e2e8f0", relief="flat", padx=8, pady=6)
        sb = ttk.Scrollbar(bottom, command=self.log_txt.yview)
        self.log_txt.configure(yscrollcommand=sb.set)
        sb.pack(side="right", fill="y")
        self.log_txt.pack(fill="both", expand=True)
        for tag, col in (("ok", "#34d399"), ("err", "#f87171"), ("warn", "#fbbf24"), ("dev", "#93c5fd"), ("step", "#f0abfc")):
            self.log_txt.tag_configure(tag, foreground=col)

    def set_language(self, code: str):
        if self.busy:
            messagebox.showinfo(APP_NAME, T("lang_busy"), parent=self)
            self.lang_var.set(next(l for c, l in i18n.languages() if c == i18n.lang()))
            return
        self.stop_monitor()
        log_text = self.log_txt.get("1.0", "end-1c")
        tab = self.nb.index("current")
        i18n.set_lang(code)
        self.settings["lang"] = code
        save_settings(self.settings)
        for w in self.winfo_children():
            w.destroy()
        self._style()
        if self.board_var.get() in ("", ) or not self.chip_ok:
            self.board_var.set(T("plug_in"))
        self.status_var.set(T("ready"))
        self._build()
        self.log_txt.insert("end", log_text + ("\n" if log_text else ""))
        self.nb.select(tab)
        self.refresh_ports(auto=False)

    def _field(self, parent, row, label, hint, var, show=None, width=36, combo=False):
        ttk.Label(parent, text=label).grid(row=row, column=0, sticky="w", padx=(0, 10))
        if combo:
            w = ttk.Combobox(parent, textvariable=var, width=width - 2)
        else:
            w = ttk.Entry(parent, textvariable=var, width=width, show=show or "", justify="right" if i18n.is_rtl() and not show else "left")
        w.grid(row=row, column=1, sticky="we", pady=3)
        if hint:
            ttk.Label(parent, text=hint, style="Hint.TLabel").grid(row=row, column=2, sticky="w", padx=8)
        return w

    def _eye(self, parent, row, entry):
        v = tk.BooleanVar(value=False)
        ttk.Checkbutton(parent, text=T("show"), variable=v, command=lambda: entry.configure(show="" if v.get() else "•")).grid(row=row, column=3, sticky="w")

    def _esp_tab(self, nb):
        outer = ttk.Frame(nb, padding=12)
        f1 = ttk.LabelFrame(outer, text=T("sec_hotspot"), padding=10)
        f1.pack(fill="x")
        self._field(f1, 0, T("hotspot_name"), T("hint_hotspot_name"), self.v["apssid"])
        e = self._field(f1, 1, T("hotspot_pw"), T("hint_hotspot_pw"), self.v["appw"], show="•")
        self._eye(f1, 1, e)
        self._field(f1, 2, T("web_user"), T("hint_web_user"), self.v["webuser"])
        e = self._field(f1, 3, T("web_pass"), T("hint_web_pass"), self.v["webpass"], show="•")
        self._eye(f1, 3, e)
        hi = ttk.Frame(f1)
        hi.grid(row=4, column=0, columnspan=4, sticky="we", pady=(4, 0))
        ttk.Label(hi, text=T("hotspot_info"), style="Hint.TLabel", wraplength=760).pack(side="left")
        ttk.Button(hi, text=T("btn_hotspot_how"), command=self.hotspot_help).pack(side="right")

        f2 = ttk.LabelFrame(outer, text=T("sec_wifi") + "  – " + T("hint_optional"), padding=10)
        f2.pack(fill="x", pady=8)
        self.ssid_cb = self._field(f2, 0, T("wifi_name"), "", self.v["ssid"], combo=True)
        self.scan_btn = ttk.Button(f2, text=T("scan_btn"), command=self.scan_wifi)
        self.scan_btn.grid(row=0, column=2, sticky="w", padx=8)
        e = self._field(f2, 1, T("wifi_pw"), T("hint_wifi_pw"), self.v["pass"], show="•")
        self._eye(f2, 1, e)

        f3 = ttk.LabelFrame(outer, text=T("sec_cloud") + "  – " + T("hint_optional"), padding=10)
        f3.pack(fill="x")
        self._field(f3, 0, T("dev_id"), T("hint_dev_id"), self.v["dev"])
        e = self._field(f3, 1, T("mqtt_pw"), T("hint_mqtt_pw"), self.v["mqttpass"], show="•")
        self._eye(f3, 1, e)
        self._field(f3, 2, T("broker"), "mqtts://host:8883", self.v["broker"])
        for f in (f1, f2, f3):
            f.columnconfigure(1, weight=1)

        opt = ttk.Frame(outer, padding=(0, 10, 0, 0))
        opt.pack(fill="x")
        ttk.Checkbutton(opt, text=T("opt_flash"), variable=self.do_flash).grid(row=0, column=0, sticky="w")
        ttk.Checkbutton(opt, text=T("opt_erase"), variable=self.do_erase).grid(row=0, column=1, sticky="w", padx=12)
        fw = T("fw_bundled", v=self.manifest["version"]) if self.manifest else T("fw_none")
        ttk.Radiobutton(opt, text=fw, value="bundled", variable=self.fw_choice, state="normal" if self.manifest else "disabled").grid(row=1, column=0, sticky="w", pady=(6, 0))
        cf = ttk.Frame(opt)
        cf.grid(row=1, column=1, sticky="w", padx=12, pady=(6, 0))
        ttk.Radiobutton(cf, text=T("fw_custom"), value="custom", variable=self.fw_choice).pack(side="left")
        ttk.Entry(cf, textvariable=self.custom_bin, width=22).pack(side="left", padx=4)
        ttk.Button(cf, text="…", width=3, command=self.pick_bin).pack(side="left")
        ttk.Combobox(cf, textvariable=self.custom_off, state="readonly", width=16, values=[OFF_APP, OFF_FULL]).pack(side="left", padx=4)

        # own row so long translations never squeeze the main button
        btns = ttk.Frame(opt)
        btns.grid(row=2, column=0, columnspan=3, sticky="w", pady=(10, 0))
        self.go_btn = ttk.Button(btns, text=T("btn_go"), style="Big.TButton", command=self.flash_and_setup)
        self.go_btn.pack(side="left")
        ttk.Button(btns, text=T("btn_read"), command=self.read_settings).pack(side="left", padx=(10, 0), ipady=4)
        ttk.Button(btns, text=T("btn_dash"), command=self.open_dashboard).pack(side="left", padx=(6, 0), ipady=4)
        return outer

    def _tools_tab(self, nb):
        f = ttk.Frame(nb, padding=16)
        rows = [
            ("tl_detect", "td_detect", self.detect),
            ("tl_save", "td_save", lambda: self.flash_and_setup(force_no_flash=True)),
            ("tl_ap", "td_ap", lambda: self.console_cmd("AP", "[portal]")),
            ("tl_reboot", "td_reboot", lambda: self.console_cmd("REBOOT", None)),
            ("tl_factory", "td_factory", self.factory_reset),
            ("tl_erase", "td_erase", self.erase_all),
            ("tl_backup", "td_backup", self.backup_flash),
            ("tl_driver", "td_driver", self.install_driver),
        ]
        for i, (t, d, fn) in enumerate(rows):
            ttk.Button(f, text=T(t), width=26, command=fn).grid(row=i, column=0, sticky="w", pady=4)
            ttk.Label(f, text=T(d), style="Hint.TLabel", wraplength=640).grid(row=i, column=1, sticky="w", padx=10)
        ttk.Label(f, text=T("tools_hint"), style="Hint.TLabel", wraplength=900).grid(row=len(rows), column=0, columnspan=2, sticky="w", pady=(16, 0))
        return f

    def _app_tab(self, nb):
        f = ttk.Frame(nb, padding=14)
        ttk.Label(f, text=T("app_title"), style="H.TLabel").grid(row=0, column=0, columnspan=4, sticky="w")
        ttk.Label(f, text=T("app_intro"), style="Hint.TLabel", wraplength=920).grid(row=1, column=0, columnspan=4, sticky="w", pady=(0, 8))
        self._field(f, 2, T("app_url"), T("hint_app_url"), self.app_url, width=44)
        self._field(f, 3, T("app_name"), T("hint_app_name"), self.app_name, width=44)
        ttk.Label(f, text=T("app_icon")).grid(row=4, column=0, sticky="w")
        ic = ttk.Frame(f)
        ic.grid(row=4, column=1, sticky="we", pady=3)
        ttk.Entry(ic, textvariable=self.app_icon).pack(side="left", fill="x", expand=True)
        ttk.Button(ic, text=T("browse"), command=self.pick_icon).pack(side="left", padx=4)
        ttk.Label(f, text=T("hint_app_icon"), style="Hint.TLabel").grid(row=4, column=2, sticky="w", padx=8)
        self._field(f, 5, T("app_pkg"), T("hint_app_pkg"), self.app_pkg, width=44)
        f.columnconfigure(1, weight=1)

        btns = ttk.Frame(f, padding=(0, 10, 0, 0))
        btns.grid(row=6, column=0, columnspan=4, sticky="w")
        self.apk_btn = ttk.Button(btns, text=T("app_build"), style="Big.TButton", command=self.build_apk)
        self.apk_btn.pack(side="left")
        if not apkbuilder.available():
            self.apk_btn.configure(state="disabled")
        ttk.Button(btns, text=T("app_qr_site"), command=self.qr_website).pack(side="left", padx=8)
        self.apk_save_btn = ttk.Button(btns, text=T("app_save"), command=self.save_apk, state="disabled")
        self.apk_save_btn.pack(side="left")

        qr = ttk.Frame(f, padding=(0, 10, 0, 0))
        qr.grid(row=7, column=0, columnspan=4, sticky="we")
        self.qr_canvas = tk.Canvas(qr, width=210, height=210, bg="white", highlightthickness=1, highlightbackground="#d4d4d8")
        self.qr_canvas.pack(side="left")
        self.qr_text = tk.StringVar(value=T("app_qr_hint") if apkbuilder.available() else T("app_unavailable"))
        ttk.Label(qr, textvariable=self.qr_text, wraplength=640, justify="left").pack(side="left", padx=14, anchor="n")
        if self.last_apk:
            self.apk_save_btn.configure(state="normal")
        return f

    def _uno_tab(self, nb):
        f = ttk.Frame(nb, padding=16)
        ttk.Label(f, text=T("uno_title"), style="H.TLabel").grid(row=0, column=0, columnspan=3, sticky="w")
        ttk.Label(f, text=T("uno_hint"), style="Hint.TLabel", wraplength=900).grid(row=1, column=0, columnspan=3, sticky="w", pady=(0, 10))
        ttk.Label(f, text=T("board")).grid(row=2, column=0, sticky="w")
        ttk.Combobox(f, textvariable=self.uno_board, values=list(UNO_BOARDS), state="readonly", width=52).grid(row=2, column=1, sticky="w", pady=4)
        ttk.Label(f, text=T("sketch_hex")).grid(row=3, column=0, sticky="w")
        ttk.Entry(f, textvariable=self.hex_path, width=54).grid(row=3, column=1, sticky="we", pady=4)
        ttk.Button(f, text=T("browse"), command=self.pick_hex).grid(row=3, column=2, padx=6)
        ttk.Checkbutton(f, text=T("verify_after"), variable=self.uno_verify).grid(row=4, column=1, sticky="w")
        ttk.Button(f, text=T("upload_btn"), style="Big.TButton", command=self.upload_uno).grid(row=5, column=1, sticky="w", pady=12)
        f.columnconfigure(1, weight=1)
        return f

    def _monitor_tab(self, nb):
        f = ttk.Frame(nb, padding=12)
        bar = ttk.Frame(f)
        bar.pack(fill="x")
        self.mon_btn = ttk.Button(bar, text=T("mon_close") if self.monitor else T("mon_open"), command=self.toggle_monitor)
        self.mon_btn.pack(side="left")
        ttk.Label(bar, text=T("mon_hint"), style="Hint.TLabel").pack(side="left")
        row = ttk.Frame(f, padding=(0, 10, 0, 0))
        row.pack(fill="x")
        e = ttk.Entry(row, textvariable=self.mon_in)
        e.pack(side="left", fill="x", expand=True)
        e.bind("<Return>", lambda _: self.monitor_send())
        ttk.Button(row, text=T("send"), command=self.monitor_send).pack(side="left", padx=6)
        return f

    # ---------- plumbing
    def post(self, kind, *payload):
        self.q.put((kind, *payload))

    def _pump(self):
        try:
            while True:
                kind, *p = self.q.get_nowait()
                if kind == "log":
                    self._log(p[0], p[1] if len(p) > 1 else None)
                elif kind == "progress":
                    self.progress["value"] = p[0]
                elif kind == "status":
                    self.status_var.set(p[0])
                elif kind == "board":
                    self.board_var.set(p[0])
                elif kind == "done":
                    self._set_busy(False)
                elif kind == "msg":
                    (messagebox.showerror if p[0] == "error" else messagebox.showwarning if p[0] == "warn" else messagebox.showinfo)(APP_NAME, p[1], parent=self)
                elif kind == "ssids":
                    self.ssid_cb["values"] = p[0]
                    if p[0] and not self.v["ssid"].get():
                        self.v["ssid"].set(p[0][0])
                elif kind == "call":
                    p[0]()
        except queue.Empty:
            pass
        except tk.TclError:
            pass  # widget replaced by a language switch
        self.after(50, self._pump)

    def _log(self, text, tag=None):
        if tag is None:
            low = text.lower()
            tag = "err" if ("error" in low or "failed" in low or low.startswith("err")) else "warn" if "warning" in low else None
        self.log_txt.insert("end", text + "\n", tag or ())
        self.log_txt.see("end")

    def copy_log(self):
        self.clipboard_clear()
        self.clipboard_append(self.log_txt.get("1.0", "end"))
        self.status_var.set(T("log_copied"))

    def _set_busy(self, b: bool):
        self.busy = b
        for w in (getattr(self, "go_btn", None), getattr(self, "scan_btn", None), getattr(self, "apk_btn", None)):
            if w is not None:
                try:
                    w.configure(state="disabled" if b or (w is self.apk_btn and not apkbuilder.available()) else "normal")
                except tk.TclError:
                    pass
        if not b:
            self.progress["value"] = 0
            self.status_var.set(T("ready"))

    def run_task(self, title, fn, needs_port=True):
        if self.busy:
            messagebox.showinfo(APP_NAME, T("busy_wait"), parent=self)
            return
        port = self.port()
        if needs_port and not port:
            messagebox.showwarning(APP_NAME, T("no_board"), parent=self)
            return
        if needs_port:
            self.stop_monitor()
        self._set_busy(True)
        self.post("status", title + "…")
        self.post("log", f"── {title}{' – ' + port if needs_port else ''} ──", "step")

        def worker():
            try:
                fn(port)
            except Exception as e:  # noqa: BLE001
                self.post("log", "Error: " + str(e), "err")
                self.post("log", traceback.format_exc(), "err")
                self.post("msg", "error", T("task_failed", title=title, err=e) + "\n\n" + hint_for(str(e)))
            finally:
                self.post("done")
        threading.Thread(target=worker, daemon=True).start()

    # ---------- ports & drivers
    def port(self) -> str | None:
        v = self.port_var.get()
        return v.split(" ")[0] if v else None

    def refresh_ports(self, auto: bool):
        ports = list_serial_ports()
        labels = [f"{p.device}  –  {usb_name(p)}" for p in ports]
        try:
            self.port_cb["values"] = labels
        except tk.TclError:
            return
        new = [p for p in ports if p.device not in self.known_ports]
        current = self.port()
        if new and (auto or not current):
            self.port_var.set(labels[ports.index(new[-1])])
        elif current and current not in [p.device for p in ports]:
            self.port_var.set(labels[0] if labels else "")
        elif not current and labels:
            self.port_var.set(labels[0])
        if not labels:
            self.port_var.set("")
        self.known_ports = {p.device for p in ports}
        if auto and new and not self.busy and self.monitor is None:
            p = new[-1]
            self.post("log", T("usb_plugged", port=p.device, name=usb_name(p)), "step")
            self.detect()
        if not labels:
            self._check_drivers()

    def _check_drivers(self):
        """No serial port: look for a plugged-in USB-serial chip whose driver is missing."""
        if time.time() - self._drv_checked < 8:
            return
        self._drv_checked = time.time()

        def bg():
            missing = drivers.missing_adapters()
            if missing:
                self.post("board", T("drv_missing", chip=missing[0]))
                self.post("log", T("drv_missing", chip=", ".join(missing)), "warn")
        threading.Thread(target=bg, daemon=True).start()

    def _watch_ports(self):
        try:
            current = {p.device for p in list_serial_ports()}
            if current != self.known_ports:
                self.refresh_ports(auto=True)
            elif not current:
                self._check_drivers()
        finally:
            self.after(1500, self._watch_ports)

    def install_driver(self):
        missing = drivers.missing_adapters()
        chip = missing[0] if missing else None
        if chip is None:
            chip = "CP210x" if messagebox.askyesno(APP_NAME, T("drv_pick"), parent=self) else "CH340"
        if not messagebox.askyesno(APP_NAME, T("drv_ask", chip=chip), parent=self):
            return

        def task(_):
            if not drivers.bundled(chip):
                self.post("call", lambda: webbrowser.open(drivers.OFFICIAL[chip]))
                self.post("msg", "info", T("drv_web"))
                return
            self.post("status", T("drv_installing"))
            code = drivers.install(chip)
            if code == 0:
                self.post("log", T("drv_done"), "ok")
                self.post("msg", "info", T("drv_done"))
            else:
                self.post("msg", "error", T("drv_failed", code=code))
        self.run_task(T("t_driver"), task, needs_port=False)

    # ---------- detect
    def detect(self):
        def task(port):
            pinfo = next((p for p in list_serial_ports() if p.device == port), None)
            usb = usb_name(pinfo) if pinfo else "?"
            if pinfo and is_official_arduino(pinfo):
                self._detect_arduino(port, usb)
                return
            self.post("log", T("looking_esp"))
            try:
                esp = esp_connect(port, attempts=2)
            except Exception:  # noqa: BLE001
                self.post("log", T("no_esp"))
                if not self._detect_arduino(port, usb):
                    self.post("board", T("no_answer_board", port=port, usb=usb))
                    self.chip_ok = False
                return
            try:
                info = esp_describe(esp)
                esp = run_stub(esp)
                attach_flash(esp)
                size = detect_flash_size(esp) or "?"
                reset_chip(esp, "hard-reset")
            finally:
                esp_close(esp)
            self.chip_ok = info["chip"] == "ESP32"
            text = f"✔ {info.get('desc', info['chip'])} · {size} flash · MAC {info.get('mac', '?')}"
            if info.get("features"):
                text += f" · {info['features']}"
            if not self.chip_ok:
                text += T("chip_unsupported", chip=info["chip"])
            elif size not in ("4MB", "8MB", "16MB", "32MB", "?"):
                text += T("needs_4mb")
            self.post("board", text)
            self.post("log", text, "ok")
            if self.chip_ok and not self.v["apssid"].get() and info.get("mac"):
                tail = info["mac"].replace(":", "")[-4:]
                self.post("call", lambda: self.v["apssid"].set(f"RelayHub-{tail}"))
        self.run_task(T("t_detect"), task)

    def _detect_arduino(self, port, usb) -> bool:
        self.post("log", T("checking_arduino"))
        r = probe_arduino(port)
        if r:
            text = T("arduino_found", usb=usb, r=r)
            self.post("board", text)
            self.post("log", text, "ok")
            self.post("call", lambda: self.nb.select(3))
            return True
        if "Arduino" in usb:
            self.post("board", T("arduino_usb_only", usb=usb, port=port))
            return True
        return False

    # ---------- validation
    def _save_settings(self, extra: dict | None = None):
        d = {**self.settings, **{k: v.get() for k, v in self.v.items() if k in REMEMBER},
             "hex_path": self.hex_path.get(), "uno_board": self.uno_board.get(), "lang": i18n.lang(),
             "app_url": self.app_url.get(), "app_name": self.app_name.get(), "app_icon": self.app_icon.get(), "app_pkg": self.app_pkg.get()}
        d.update(extra or {})
        self.settings = d
        save_settings(d)

    def hotspot_help(self):
        messagebox.showinfo(T("btn_hotspot_how"), T("hotspot_how", ap=self.v["apssid"].get().strip() or "RelayHub-XXXX",
                                                       user=self.v["webuser"].get().strip() or "admin"), parent=self)

    def collect(self, need_cloud: bool) -> dict | None:
        g = {k: v.get() for k, v in self.v.items()}
        g["apssid"], g["dev"], g["broker"] = g["apssid"].strip(), g["dev"].strip().lower(), g["broker"].strip()
        errs = []
        b = lambda s: len(s.encode("utf-8"))  # noqa: E731
        if b(g["apssid"]) > 32:
            errs.append(T("e_ap_name"))
        if not 8 <= b(g["appw"]) <= 63:
            errs.append(T("e_ap_pw"))
        g["webuser"] = g["webuser"].strip() or "admin"
        g["webpass"] = g["webpass"] or "admin"
        if b(g["webuser"]) > 32 or not 5 <= b(g["webpass"]) <= 63 and g["webpass"] != "admin":
            errs.append(T("e_web"))
        g["ssid"] = g["ssid"].strip()
        if b(g["ssid"]) > 32:   # empty = set it later on the setup page
            errs.append(T("e_ssid"))
        if g["pass"] and not 8 <= b(g["pass"]) <= 63:
            errs.append(T("e_wifi_pw"))
        if need_cloud and (g["dev"] or g["mqttpass"]):   # all empty = set it later on the setup page
            if not DEVICE_ID_RE.match(g["dev"]):
                errs.append(T("e_dev"))
            if not re.match(r"^mqtts?://[^\s/:]+(:\d{1,5})?/?$", g["broker"]):
                errs.append(T("e_broker"))
        if errs:
            messagebox.showerror(APP_NAME, T("fix_title") + "\n\n• " + "\n• ".join(errs), parent=self)
            return None
        self._save_settings()
        return g

    def firmware_parts(self) -> list[tuple[int, str]] | None:
        if self.fw_choice.get() == "bundled" and self.manifest:
            return [(int(p["offset"], 16), p["path"]) for p in self.manifest["parts"]]
        path = self.custom_bin.get().strip()
        if not os.path.isfile(path):
            messagebox.showerror(APP_NAME, T("choose_bin"), parent=self)
            return None
        return [(0x0 if self.custom_off.get() == OFF_FULL else 0x10000, path)]

    # ---------- main flow
    def flash_and_setup(self, force_no_flash=False):
        g = self.collect(need_cloud=True)
        if not g:
            return
        do_flash = self.do_flash.get() and not force_no_flash
        parts = self.firmware_parts() if do_flash else []
        if do_flash and parts is None:
            return
        erase = do_flash and self.do_erase.get()
        if erase and not messagebox.askyesno(APP_NAME, T("erase_confirm"), parent=self):
            return

        def task(port):
            t0 = time.time()
            if do_flash:
                self.post("status", T("s_connecting"))
                esp = esp_connect(port)
                try:
                    info = esp_describe(esp)
                    self.post("log", T("chip_log", d=info.get("desc", info["chip"]), mac=info.get("mac", "?")), "ok")
                    if info["chip"] != "ESP32":
                        raise RuntimeError(T("err_not_esp32", chip=info["chip"]))
                    esp = run_stub(esp)
                    try:
                        esp.change_baud(460800)
                    except Exception:  # noqa: BLE001
                        self.post("log", T("staying_115200"))
                    attach_flash(esp)
                    size = detect_flash_size(esp)
                    if size in ("1MB", "2MB"):
                        raise RuntimeError(T("err_flash_small", size=size))
                    if erase:
                        self.post("status", T("s_erasing"))
                        erase_flash(esp)
                    self.post("status", T("s_writing"))
                    write_flash(esp, parts)
                    self.post("log", T("fw_written"), "ok")
                    reset_chip(esp, "hard-reset")
                finally:
                    esp_close(esp)
                time.sleep(0.4)

            self.post("status", T("s_wait_fw"))
            self.post("progress", 0)
            con = Console(port, lambda l: self.post("log", "  » " + l, "dev"))
            try:
                info = con.info(10)
                for _ in range(2):   # board silent: it may be stuck in download mode after the flash -> reset it ourselves
                    if info:
                        break
                    self.post("log", T("resetting_board"), "warn")
                    con.reset_run()
                    info = con.info(15)
                if not info:
                    raise RuntimeError(T("no_console"))
                self.post("log", T("fw_on", fw=info.get("fw"), chip=info.get("chip"), mac=info.get("mac")), "ok")
                self.post("status", T("s_saving"))
                values = [("apssid", g["apssid"]), ("appw", g["appw"])]
                if g["ssid"]:
                    values += [("ssid", g["ssid"]), ("pass", g["pass"])]
                if g["dev"]:
                    values += [("dev", g["dev"]), ("broker", g["broker"])]
                if info.get("webUser") is not None:   # firmware 1.3+ has the setup-page login
                    values += [("webuser", "" if g["webuser"] == "admin" else g["webuser"]),
                               ("webpass", "" if g["webpass"] == "admin" else g["webpass"])]
                if g["mqttpass"]:
                    values.append(("mqttpass", g["mqttpass"]))
                elif g["dev"] and not info.get("hasMqttPass"):
                    raise RuntimeError(T("need_mqtt"))
                for i, (k, val) in enumerate(values):
                    err = con.set_value(k, val)
                    if err:
                        raise RuntimeError(T("refused", k=k, err=err))
                    self.post("progress", 100 * (i + 1) / len(values))
                check = con.info(5) or {}
                want_ap = g["apssid"] or check.get("apSsid", "")
                if (g["ssid"] and check.get("ssid") != g["ssid"]) or (g["dev"] and (check.get("dev") != g["dev"] or check.get("broker") != g["broker"])) or check.get("apSsid") != want_ap:
                    raise RuntimeError(T("readback_fail"))
                self.post("log", T("saved_ok"), "ok")

                self.post("status", T("s_rebooting"))
                con.send("REBOOT")
                partial = not g["ssid"] or not (g["dev"] or info.get("dev")) or not (g["mqttpass"] or info.get("hasMqttPass"))
                result = "partial" if partial else self._watch_boot(con, 75)
            finally:
                con.close()
            took = int(time.time() - t0)
            ap = g["apssid"] or "RelayHub-XXXX"
            if result == "partial":
                self.post("msg", "info", T("done_partial", ap=ap, user=g["webuser"]))
            elif result == "mqtt":
                self.post("msg", "info", T("done_ok", s=took, ssid=g["ssid"], ap=ap))
            elif result == "wifi":
                self.post("msg", "warn", T("cloud_fail", dev=g["dev"]))
            elif result == "wifi_fail":
                self.post("msg", "error", T("wifi_fail", ssid=g["ssid"], ap=ap))
            else:
                self.post("msg", "warn", T("timeout_msg"))
        self.run_task(T("t_flash") if do_flash else T("t_save"), task)

    def _watch_boot(self, con: Console, timeout: float) -> str:
        state = {"wifi": False, "fails": 0}

        def pred(line):
            if "[wifi] connected" in line:
                state["wifi"] = True
                self.post("log", T("wifi_ok_log"), "ok")
                self.post("progress", 60)
            elif "connect failed" in line:
                state["fails"] += 1
                if state["fails"] >= 3:
                    return True
            elif "[mqtt] connected" in line:
                self.post("progress", 100)
                return True
            return False
        end = time.time() + timeout
        line = con.wait(pred, timeout)
        if line and "[mqtt] connected" in line:
            self.post("log", T("broker_ok_log"), "ok")
            return "mqtt"
        if state["wifi"]:
            rest = max(5.0, end - time.time())
            if con.wait(lambda l: "[mqtt] connected" in l, rest):
                return "mqtt"
            return "wifi"
        return "wifi_fail" if state["fails"] else "timeout"

    def read_settings(self):
        def task(port):
            con = Console(port, lambda l: self.post("log", "  » " + l, "dev"))
            try:
                info = con.info(12)
            finally:
                con.close()
            if not info:
                raise RuntimeError(T("no_fw_answer"))
            for k in ("apssid", "ssid", "dev", "broker"):
                src = {"apssid": "apSsid"}.get(k, k)
                if info.get(src):
                    val = info[src]
                    self.post("call", lambda k=k, val=val: self.v[k].set(val))
            line1 = T("sum_fw", fw=info.get("fw"), chip=info.get("chip"), rev=info.get("rev"), mb=info.get("flashMB"), mac=info.get("mac"))
            line2 = T("sum_net", ssid=info.get("ssid") or "—",
                      wifi=(T("connected") + " " + info.get("ip", "")) if info.get("wifi") else T("not_connected"),
                      cloud=T("connected") if info.get("mqtt") else T("not_connected"), dev=info.get("dev") or "—", n=info.get("channels"))
            self.post("board", f"✔ {line1}  ·  {line2}")
            self.post("log", line1 + "\n" + line2, "ok")
        self.run_task(T("t_read"), task)

    def scan_wifi(self):
        def task(port):
            con = Console(port, lambda l: self.post("log", "  » " + l, "dev") if not l.startswith("SCAN ") else None)
            try:
                if not con.info(12):
                    raise RuntimeError(T("scan_needs_fw"))
                line = con.ask("SCAN", "SCAN ", 12)
            finally:
                con.close()
            if not line or not line.startswith("SCAN "):
                raise RuntimeError(T("scan_failed"))
            nets = json.loads(line[5:])
            names = []
            for n in sorted(nets, key=lambda n: -n["rssi"]):
                if n["ssid"] and n["ssid"] not in names:
                    names.append(n["ssid"])
            self.post("ssids", names)
            self.post("log", T("found_nets", n=len(names), names=", ".join(names[:12])), "ok")
        self.run_task(T("t_scan"), task)

    def console_cmd(self, cmd, expect):
        def task(port):
            con = Console(port, lambda l: self.post("log", "  » " + l, "dev"))
            try:
                if not con.info(10):
                    raise RuntimeError(T("no_answer_fw"))
                con.send(cmd)
                if expect:
                    con.wait(lambda l: expect in l, 6)
                else:
                    time.sleep(1)
            finally:
                con.close()
        self.run_task(T("t_cmd", c=cmd), task)

    def factory_reset(self):
        if messagebox.askyesno(APP_NAME, T("factory_confirm"), parent=self):
            self.console_cmd("FACTORY", "OK erased")

    def erase_all(self):
        if not messagebox.askyesno(APP_NAME, T("erase_all_confirm"), icon="warning", parent=self):
            return

        def task(port):
            esp = esp_connect(port)
            try:
                esp = run_stub(esp)
                attach_flash(esp)
                erase_flash(esp)
                reset_chip(esp, "hard-reset")
            finally:
                esp_close(esp)
            self.post("log", T("flash_erased"), "ok")
        self.run_task(T("t_erase"), task)

    def backup_flash(self):
        path = filedialog.asksaveasfilename(parent=self, defaultextension=".bin", initialfile="esp32-backup.bin", filetypes=[("Binary", "*.bin")])
        if not path:
            return
        from esptool.cmds import read_flash

        def task(port):
            esp = esp_connect(port)
            try:
                esp = run_stub(esp)
                try:
                    esp.change_baud(460800)
                except Exception:  # noqa: BLE001
                    pass
                attach_flash(esp)
                size = detect_flash_size(esp) or "4MB"
                read_flash(esp, 0, int(size.replace("MB", "")) * 1024 * 1024, path)
                reset_chip(esp, "hard-reset")
            finally:
                esp_close(esp)
            self.post("log", T("backup_saved", size=size, path=path), "ok")
        self.run_task(T("t_backup"), task)

    def open_dashboard(self):
        m = re.match(r"^mqtts?://([^:/]+)", self.v["broker"].get())
        webbrowser.open(f"https://{m.group(1)}" if m else "https://")

    def pick_bin(self):
        p = filedialog.askopenfilename(parent=self, filetypes=[("ESP32 firmware", "*.bin"), ("*", "*.*")])
        if p:
            self.custom_bin.set(p)
            self.fw_choice.set("custom")
            if os.path.getsize(p) >= 2 * 1024 * 1024 or "merged" in os.path.basename(p).lower():
                self.custom_off.set(OFF_FULL)

    # ---------- mobile app
    def pick_icon(self):
        p = filedialog.askopenfilename(parent=self, filetypes=[("PNG / JPG", "*.png;*.jpg;*.jpeg"), ("*", "*.*")])
        if p:
            self.app_icon.set(p)

    def _app_inputs(self) -> dict | None:
        url, name = self.app_url.get().strip(), self.app_name.get().strip()
        errs = []
        if not re.match(r"^https?://[^\s/]+\.[^\s]+$", url) and not re.match(r"^https?://(localhost|\d+\.\d+\.\d+\.\d+)(:\d+)?(/.*)?$", url):
            errs.append(T("e_app_url"))
        if not 1 <= len(name) <= 30:
            errs.append(T("e_app_name"))
        icon = self.app_icon.get().strip()
        if icon and not os.path.isfile(icon):
            errs.append(T("e_app_icon"))
        pkg = self.app_pkg.get().strip() or apkbuilder.package_for(url)
        if not apkbuilder.valid_package(pkg):
            errs.append(T("e_app_pkg"))
        if errs:
            messagebox.showerror(APP_NAME, T("fix_title") + "\n\n• " + "\n• ".join(errs), parent=self)
            return None
        if url.startswith("http://") and not messagebox.askyesno(APP_NAME, T("app_http_warn"), parent=self):
            return None
        return {"url": url, "name": name, "icon": icon or None, "pkg": pkg}

    def build_apk(self):
        a = self._app_inputs()
        if not a:
            return
        versions = dict(self.settings.get("app_versions", {}))
        code = int(versions.get(a["pkg"], 0)) + 1
        out_dir = os.path.join(os.path.expanduser("~"), "Documents", "RelayHub")
        safe = re.sub(r"[^A-Za-z0-9_-]+", "-", a["name"]).strip("-") or "app"
        out = os.path.join(out_dir, f"{safe}-v{code}.apk")

        def task(_):
            os.makedirs(out_dir, exist_ok=True)
            apkbuilder.build_apk(url=a["url"], name=a["name"], package=a["pkg"], icon=a["icon"], version_code=code,
                                 out_path=out, log=lambda m: self.post("log", m), progress=lambda p: self.post("progress", p))
            versions[a["pkg"]] = code
            self.post("call", lambda: self._save_settings({"app_versions": versions, "app_pkg": a["pkg"]}))
            self.post("call", lambda: self.app_pkg.set(a["pkg"]))
            self.last_apk = out
            self.post("log", T("app_built", path=out), "ok")
            self.post("call", lambda: self._show_apk_qr(out))
        self.run_task(T("t_apk"), task, needs_port=False)

    def _serve(self, path: str) -> str | None:
        if self.server is None:
            try:
                self.server = apkbuilder.LanServer()
            except OSError as e:
                self.post("log", f"Error: {e}", "err")
                return None
        return self.server.share(path)

    def _show_apk_qr(self, path: str):
        try:
            self.apk_save_btn.configure(state="normal")
        except tk.TclError:
            pass
        link = self._serve(path)
        if link:
            self._draw_qr(link)
            self.qr_text.set(T("app_qr_apk", link=link, path=path))
        else:
            self.qr_text.set(T("app_no_lan", path=path))
        try:
            os.startfile(os.path.dirname(path))  # type: ignore[attr-defined]
        except Exception:  # noqa: BLE001
            pass

    def qr_website(self):
        url = self.app_url.get().strip()
        if not re.match(r"^https?://", url):
            messagebox.showerror(APP_NAME, T("e_app_url"), parent=self)
            return
        self._draw_qr(url)
        self.qr_text.set(T("app_qr_pwa", url=url))

    def _draw_qr(self, text: str):
        c = self.qr_canvas
        c.delete("all")
        m = apkbuilder.qr_matrix(text)
        n = len(m)
        cell = max(1, 200 // (n + 2))
        off = (210 - cell * n) // 2
        for y, row in enumerate(m):
            for x, on in enumerate(row):
                if on:
                    c.create_rectangle(off + x * cell, off + y * cell, off + (x + 1) * cell, off + (y + 1) * cell, fill="black", width=0)

    def save_apk(self):
        if not self.last_apk or not os.path.isfile(self.last_apk):
            return
        p = filedialog.asksaveasfilename(parent=self, defaultextension=".apk", initialfile=os.path.basename(self.last_apk), filetypes=[("Android app", "*.apk")])
        if p:
            import shutil
            shutil.copyfile(self.last_apk, p)
            self.post("log", T("app_saved", path=p), "ok")

    # ---------- Arduino
    def pick_hex(self):
        p = filedialog.askopenfilename(parent=self, filetypes=[("Arduino sketch", "*.hex"), ("*", "*.*")])
        if p:
            self.hex_path.set(p)

    def upload_uno(self):
        path = self.hex_path.get().strip()
        if not os.path.isfile(path):
            messagebox.showerror(APP_NAME, T("need_hex"), parent=self)
            return
        if "bootloader" in os.path.basename(path).lower():
            messagebox.showerror(APP_NAME, T("not_bootloader_hex"), parent=self)
            return
        baud = UNO_BOARDS[self.uno_board.get()]
        verify = self.uno_verify.get()
        self._save_settings()

        def task(port):
            from intelhex import IntelHex
            ih = IntelHex(path)
            start, end = ih.minaddr(), ih.maxaddr() + 1
            if start != 0:
                raise RuntimeError(T("hex_not_zero"))
            if end > 32256:
                raise RuntimeError(T("hex_too_big", n=end))
            data = ih.tobinstr(start=0, size=end)
            self.post("log", T("sketch_size", n=len(data)))
            s = Stk500(port, baud)
            try:
                if not s.sync():
                    raise RuntimeError(T("uno_no_sync"))
                sig = s.signature()
                name = SIGNATURES.get(sig)
                if not name:
                    raise RuntimeError(T("uno_bad_sig", sig=sig.hex()))
                self.post("log", T("chip", name=name), "ok")
                s.enter()
                page = 128
                total = (len(data) + page - 1) // page
                for i in range(total):
                    chunk = data[i * page:(i + 1) * page]
                    chunk += b"\xff" * (page - len(chunk))
                    s.load_address(i * page)
                    s.write_page(chunk)
                    self.post("progress", 100 * (i + 1) / total / (2 if verify else 1))
                if verify:
                    for i in range(total):
                        s.load_address(i * page)
                        got = s.read_page(page)
                        want = data[i * page:(i + 1) * page]
                        if got[:len(want)] != want:
                            raise RuntimeError(T("verify_fail", a=i * page))
                        self.post("progress", 50 + 50 * (i + 1) / total)
                    self.post("log", T("verified"), "ok")
                s.leave()
            finally:
                s.close()
            self.post("msg", "info", T("uno_done", n=len(data), name=name))
        self.run_task(T("t_upload"), task)

    # ---------- serial monitor
    def toggle_monitor(self):
        if self.monitor:
            self.stop_monitor()
            return
        if self.busy:
            return
        port = self.port()
        if not port:
            return
        try:
            self.monitor = Console(port, lambda l: self.post("log", "  » " + l, "dev"))
        except serial.SerialException as e:
            messagebox.showerror(APP_NAME, T("cannot_open", port=port, err=e), parent=self)
            return
        self.mon_btn.configure(text=T("mon_close"))
        self.post("log", f"── monitor {port} @115200 ──", "step")
        mon = self.monitor

        def reader():
            while self.monitor is mon:
                try:
                    for _ in mon._lines():
                        pass
                except Exception as e:  # noqa: BLE001
                    self.post("log", T("monitor_stopped", err=e), "err")
                    self.post("call", self.stop_monitor)
                    return
        threading.Thread(target=reader, daemon=True).start()

    def stop_monitor(self):
        if self.monitor:
            m, self.monitor = self.monitor, None
            time.sleep(0.1)
            m.close()
            try:
                self.mon_btn.configure(text=T("mon_open"))
            except tk.TclError:
                pass

    def monitor_send(self):
        t = self.mon_in.get().strip()
        if self.monitor and t:
            self.monitor.send(t)
            self.post("log", "  « " + t)
            self.mon_in.set("")

    def _quit(self):
        if self.busy and not messagebox.askyesno(APP_NAME, T("quit_confirm"), parent=self):
            return
        self.stop_monitor()
        if self.server:
            self.server.stop()
        self.destroy()


def hint_for(err: str) -> str:
    e = err.lower()
    if "access is denied" in e or "permissionerror" in e or "could not open port" in e:
        return T("h_busy")
    if "failed to connect" in e or "no serial data" in e or "timed out" in e:
        return T("h_connect")
    return ""


def main():
    if "--selftest" in sys.argv:  # used by build_exe.ps1 to check the packaged EXE
        m = load_manifest()
        problems = i18n.check()
        import esptool  # noqa: F401
        from intelhex import IntelHex  # noqa: F401
        ok = bool(m) and not problems
        apk = "skipped"
        if apkbuilder.available():  # prove aapt2 + signing work from inside the packaged EXE
            out = os.path.join(os.environ.get("TEMP", "."), "relayhub-selftest.apk")
            try:
                apkbuilder.build_apk("https://example.com/", "Selftest", "com.relayhub.web.selftest", None, 1, out, log=lambda _: None)
                apk = "built" if os.path.getsize(out) > 10000 else "empty"
            except Exception as e:  # noqa: BLE001
                apk, ok = f"failed: {e}", False
        with open(os.path.join(os.environ.get("TEMP", "."), "relayhub-flasher-selftest.txt"), "w", encoding="utf-8") as f:
            f.write(f"manifest={bool(m)} apk_template={apkbuilder.available()} apk={apk} languages={len(i18n.languages())}\n" + "\n".join(problems))
        return 0 if ok else 1
    App().mainloop()
    return 0


if __name__ == "__main__":
    sys.exit(main())
