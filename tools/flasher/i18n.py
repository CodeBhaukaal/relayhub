"""Translations for RelayHub Flasher.

Every language is one file in locales/<code>.json (UTF-8):
    {"_name": "मैथिली", "_english": "Maithili", "_font": "Nirmala UI", "_rtl": false,
     "_fallback": "hi", "key": "text", ...}
en.json is the master. A key missing in a language falls back to its "_fallback"
language (if any) and then to English, so a new language can be added by
translating any subset of en.json.
"""
from __future__ import annotations

import json
import os
import sys

_HERE = getattr(sys, "_MEIPASS", os.path.dirname(os.path.abspath(__file__)))
LOCALE_DIR = os.path.join(_HERE, "locales")

_tables: dict[str, dict[str, str]] = {}
_lang = "en"


def _load() -> None:
    if _tables:
        return
    for fn in sorted(os.listdir(LOCALE_DIR)):
        if fn.endswith(".json"):
            with open(os.path.join(LOCALE_DIR, fn), encoding="utf-8") as f:
                _tables[fn[:-5]] = json.load(f)


def languages() -> list[tuple[str, str]]:
    """[(code, "Native name – English name")], English first, then by English name."""
    _load()
    rows = [(c, t.get("_name", c), t.get("_english", c)) for c, t in _tables.items()]
    rows.sort(key=lambda r: (r[0] != "en", r[2]))
    return [(c, n if n == e else f"{n} – {e}") for c, n, e in rows]


def set_lang(code: str) -> None:
    global _lang
    _load()
    _lang = code if code in _tables else "en"


def lang() -> str:
    return _lang


def meta(key: str, default=None):
    _load()
    return _tables.get(_lang, {}).get(key, default)


def font() -> str:
    return meta("_font") or "Segoe UI"


def is_rtl() -> bool:
    return bool(meta("_rtl", False))


def _chain(code: str) -> list[str]:
    """code -> its "_fallback" languages (e.g. Maithili -> Hindi) -> English."""
    out = []
    while code and code not in out and code in _tables:
        out.append(code)
        code = _tables[code].get("_fallback")
    return out + (["en"] if "en" not in out else [])


def T(key: str, **fmt) -> str:
    _load()
    text = next((_tables[c][key] for c in _chain(_lang) if _tables[c].get(key)), None) or key
    if fmt:
        try:
            return text.format(**fmt)
        except (KeyError, IndexError, ValueError):  # broken placeholder in a translation
            return _tables["en"].get(key, key).format(**fmt)
    return text


# Windows UI language id (primary LANGID) -> locale code
_WIN_LANG = {0x04: "zh", 0x39: "hi", 0x45: "bn", 0x4E: "mr", 0x4A: "te", 0x49: "ta", 0x47: "gu", 0x4B: "kn",
             0x4C: "ml", 0x46: "pa", 0x48: "or", 0x4D: "as", 0x20: "ur", 0x61: "ne", 0x57: "kok", 0x4F: "sa",
             0x59: "sd", 0x60: "ks", 0x58: "mni", 0x0A: "es", 0x0C: "fr", 0x07: "de", 0x01: "ar", 0x16: "pt",
             0x19: "ru", 0x11: "ja", 0x12: "ko", 0x21: "id", 0x1F: "tr", 0x2A: "vi", 0x1E: "th", 0x10: "it",
             0x29: "fa", 0x3E: "ms", 0x41: "sw"}


def system_lang() -> str:
    _load()
    try:
        import ctypes
        code = _WIN_LANG.get(ctypes.windll.kernel32.GetUserDefaultUILanguage() & 0x3FF, "en")
    except Exception:
        code = "en"
    return code if code in _tables else "en"


def check() -> list[str]:
    """Problems for --selftest: placeholders that differ from English."""
    import string
    _load()
    fmt = string.Formatter()
    problems = []
    en = _tables["en"]
    for code, t in _tables.items():
        for k, v in t.items():
            if k.startswith("_") or k not in en:
                if not k.startswith("_"):
                    problems.append(f"{code}: unknown key {k}")
                continue
            want = {f for _, f, _, _ in fmt.parse(en[k]) if f}
            got = {f for _, f, _, _ in fmt.parse(v) if f}
            if want != got:
                problems.append(f"{code}.{k}: placeholders {sorted(got)} != {sorted(want)}")
    return problems
