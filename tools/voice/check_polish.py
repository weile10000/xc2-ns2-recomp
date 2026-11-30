# SPDX-License-Identifier: GPL-3.0-or-later
r"""Validate a polished voice-subtitle batch against the packet it was derived from.

A polishing pass may only improve wording: it must not drop lines, blow the card width,
rewrite the official terminology back into a transliteration, or move the punctuation. This
script checks all of that mechanically and writes a review diff, so a human reads only the
lines that actually changed.

Usage:
    python tools/voice/check_polish.py --packet work/voice_pipeline/polish_packet.jsonl \
        --polished <returned.jsonl> --diff-out work/voice_pipeline/polish_diff.md

The polished file may be JSON Lines or a JSON array; each item needs "event" and "zh".
"""
import argparse
import json
import pathlib
import re
import sys

# Chinese spellings that a polishing pass likes to reintroduce. The keys are escapes on purpose:
# this file stays ASCII so the repository diff carries no game text.
FORBIDDEN = {
    "\u963f\u5c14\u65af\u7279": "\u5e7d\u754c",   # wrong transliteration -> official place name
    "\u7231\u5c14\u65af\u7279": "\u5e7d\u754c",   # second wrong transliteration
    "\u6469\u6469": "M.O.M.O.",                    # transliterated Latin name
    "\u83ab\u83ab": "M.O.M.O.",                    # second transliterated Latin name
    "\u79d1\u65af\u83ab\u65af": "KOS-MOS",        # transliterated Latin name
    "\u7279\u6d1b\u65af": "T-elos",               # transliterated Latin name
}


def load_items(path: pathlib.Path):
    text = path.read_text(encoding="utf-8").strip()
    if not text:
        return []
    if text[0] == "[":
        return json.loads(text)
    return [json.loads(line) for line in text.splitlines() if line.strip()]


def count_marks(text: str, marks: str) -> int:
    return sum(text.count(m) for m in marks)


# Korean place names and the Nopon particle: the game data has one spelling for each, and a
# polishing pass likes to "improve" them back into a fan transliteration.
FORBIDDEN_KO = {
    "\uc2a4\ud398\ub974\ube44\uc544": "\uc218\ud398\ub974\ube44\uc544",   # fan spelling -> official
    "\uc54c\uc2a4\ud2b8": "\uc544\ub974\uc2a4\ud2b8",                       # fan spelling -> official
    "\ubabd": "\ubaa8",                                                          # wrong Nopon particle
}
# Ars and Alrest are two different names; do not merge them.


def display_units(text: str) -> int:
    """Width in half-width units: Hangul and CJK are 2, ASCII and spaces are 1."""
    return sum(1 if ord(ch) < 0x1100 else 2 for ch in text)


def width_of(text: str) -> int:
    """Hangul is measured in display units (spaces cost 1); Chinese in characters."""
    if any(0xAC00 <= ord(ch) <= 0xD7A3 for ch in text):
        return display_units(text)
    return len(text)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--packet", required=True)
    ap.add_argument("--polished", required=True)
    ap.add_argument("--diff-out", default="")
    ap.add_argument("--max-change-rate", type=float, default=0.40)
    args = ap.parse_args()

    base = {r["event"]: r for r in load_items(pathlib.Path(args.packet))}
    got = {}
    for item in load_items(pathlib.Path(args.polished)):
        ev = item.get("event")
        if ev:
            got[ev] = item

    missing = sorted(set(base) - set(got))
    extra = sorted(set(got) - set(base))
    hard = []
    warn = []
    changed = []

    for ev, b in base.items():
        item = got.get(ev)
        if item is None:
            continue
        zh = (item.get("zh") or item.get("ko") or "").strip()
        if not zh:
            hard.append((ev, "empty text"))
            continue
        limit = int(b.get("limit") or 28)
        if width_of(zh) > limit:
            hard.append((ev, "too wide: %d > %d" % (width_of(zh), limit)))
        for bad, good in FORBIDDEN.items():
            if bad in zh:
                hard.append((ev, "forbidden term %s (use %s)" % (bad, good)))
        # The Aegis term is only ever written in full; a bare short form is a regression.
        if "\u5723\u676f" in zh and "\u5929\u4e4b\u5723\u676f" not in zh:
            hard.append((ev, "bare Aegis term (write the full official one)"))
        for bad, good in FORBIDDEN_KO.items():
            if bad in zh and good not in zh:
                hard.append((ev, "forbidden Korean spelling %s (use %s)" % (bad, good)))
        ja = b.get("ja", "")
        if count_marks(ja, "!\uff01") != count_marks(zh, "!\uff01"):
            warn.append((ev, "exclamation marks differ"))
        if count_marks(ja, "?\uff1f") != count_marks(zh, "?\uff1f"):
            warn.append((ev, "question marks differ"))
        if zh != (b.get("zh") or b.get("ko") or ""):
            changed.append((ev, b.get("zh") or b.get("ko") or "", zh, b.get("ja", "")))

    rate = (len(changed) / len(base)) if base else 0.0
    print("packet lines      :", len(base))
    print("returned lines    :", len(got))
    print("missing / extra   : %d / %d" % (len(missing), len(extra)))
    print("rewritten lines   : %d (%.1f%%)" % (len(changed), rate * 100))
    print("hard failures     :", len(hard))
    print("warnings          :", len(warn))
    for ev, why in hard[:20]:
        print("  FAIL %-26s %s" % (ev, why))
    for ev in missing[:10]:
        print("  MISS %s" % ev)
    for ev in extra[:10]:
        print("  EXTRA %s" % ev)
    if rate > args.max_change_rate:
        print("WARNING: %.1f%% of lines were rewritten - that is a re-translation, not a polish" % (rate * 100))

    if args.diff_out and changed:
        lines = ["# Polish diff (%d lines)" % len(changed), ""]
        for ev, old_zh, new_zh, ja in changed:
            lines.append("- %s" % ev)
            lines.append("  - ja: %s" % ja)
            lines.append("  - old: %s" % old_zh)
            lines.append("  - new: %s" % new_zh)
        pathlib.Path(args.diff_out).write_text("\n".join(lines), encoding="utf-8")
        print("diff written to", args.diff_out)

    return 1 if (hard or missing) else 0


if __name__ == "__main__":
    raise SystemExit(main())