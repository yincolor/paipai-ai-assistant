#!/usr/bin/env python3
"""Static completeness check for the i18n translation table.

Scans all .c sources under src/ for tr("...") calls and verifies that every
Chinese source string has a matching entry in kTranslations[] (src/i18n.c).
T("zh", "en") calls are self-contained (they carry their own English text) and
are intentionally skipped. tr(<variable>) calls cannot be checked statically.

Exit code 0 when every tr("...") literal is translated, 1 otherwise.
"""

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

# Matches a double-quoted C string literal (with backslash escapes).
_STR = r'"((?:[^"\\]|\\.)*)"'
_TR_RE = re.compile(r"\btr\s*\(\s*" + _STR + r"\s*\)")
_ENTRY_RE = re.compile(r"\{\s*" + _STR + r"\s*,\s*" + _STR + r"\s*\}")


def c_unescape(s: str) -> str:
    """Decode the common C string escape sequences."""
    out = []
    i = 0
    n = len(s)
    simple = {
        "n": "\n",
        "t": "\t",
        "r": "\r",
        "\\": "\\",
        '"': '"',
        "'": "'",
        "0": "\0",
        "a": "\a",
        "b": "\b",
        "f": "\f",
        "v": "\v",
    }
    while i < n:
        c = s[i]
        if c == "\\" and i + 1 < n:
            nxt = s[i + 1]
            if nxt in simple:
                out.append(simple[nxt])
                i += 2
                continue
            if nxt in "xX" and i + 3 < n:
                try:
                    out.append(chr(int(s[i + 2 : i + 4], 16)))
                    i += 4
                    continue
                except ValueError:
                    pass
            # Unknown escape: keep the backslash and next char literally.
            out.append("\\")
            out.append(nxt)
            i += 2
            continue
        out.append(c)
        i += 1
    return "".join(out)


def source_files() -> list[Path]:
    return sorted(ROOT.joinpath("src").rglob("*.c"))


def collect_used() -> set[str]:
    used = set()
    for path in source_files():
        text = path.read_text(encoding="utf-8")
        for m in _TR_RE.finditer(text):
            used.add(c_unescape(m.group(1)))
    return used


def collect_table() -> set[str]:
    text = ROOT.joinpath("src", "i18n.c").read_text(encoding="utf-8")
    keys = set()
    for m in _ENTRY_RE.finditer(text):
        keys.add(c_unescape(m.group(1)))
    return keys


def main() -> int:
    used = collect_used()
    table = collect_table()
    missing = sorted(s for s in used if s not in table)

    if missing:
        print(f"check_i18n: {len(missing)} untranslated tr(...) string(s):")
        for s in missing:
            print(f"  - {s!r}")
        return 1

    print(f"check_i18n: OK ({len(used)} tr(...) strings all translated)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
