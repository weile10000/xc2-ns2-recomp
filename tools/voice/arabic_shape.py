# SPDX-License-Identifier: GPL-3.0-or-later
r"""Shape logical-order Arabic into the visual-order presentation-form layout the
subtitle renderer expects, and convert back.

The overlay draws one codepoint at a time, left to right, with no HarfBuzz shaping
and no FriBidi reordering. An Arabic pack therefore has to ship its text already
shaped (Unicode presentation forms U+FB50-FDFF / U+FE70-FEFF) and already reversed
into visual order. This module is that transform.

Requires two small pure-Python packages:

    pip install arabic-reshaper python-bidi

Usage:
    python tools/voice/arabic_shape.py --selftest
    python tools/voice/arabic_shape.py --check <pack.json>
    python tools/voice/arabic_shape.py --shape-file in.txt --out out.txt
    python tools/voice/arabic_shape.py --unshape-file in.txt --out out.txt

--check round-trips every cue in an existing pack and reports the match rate; the
Arabic pack that ships with the project round-trips at about 99.7%, the residue
being Latin runs inside right-to-left text that the bidi algorithm orders
differently from the original author's tool.
"""
import argparse
import json
import pathlib
import sys
import unicodedata

PRES_A_LO, PRES_A_HI = 0xFB50, 0xFDFF
PRES_B_LO, PRES_B_HI = 0xFE70, 0xFEFF


def is_presentation_form(ch):
    o = ord(ch)
    return PRES_A_LO <= o <= PRES_A_HI or PRES_B_LO <= o <= PRES_B_HI


def is_arabic(ch):
    o = ord(ch)
    return (0x0600 <= o <= 0x06FF or 0x0750 <= o <= 0x077F or 0x08A0 <= o <= 0x08FF
            or PRES_A_LO <= o <= PRES_A_HI or PRES_B_LO <= o <= PRES_B_HI)


def has_arabic(text):
    return any(is_arabic(ch) for ch in text)


def shape(logical):
    """Logical-order Arabic -> visual-order presentation forms."""
    import arabic_reshaper
    from bidi.algorithm import get_display
    return get_display(arabic_reshaper.reshape(logical))


def unshape(visual):
    """Visual-order presentation forms -> logical-order Arabic.

    Pure-Latin strings are returned unchanged: a right-to-left run stores embedded
    Latin in logical order already, so reversing it would corrupt the name.
    """
    if not has_arabic(visual):
        return visual
    out = []
    for ch in visual[::-1]:
        out.append(unicodedata.normalize("NFKC", ch) if is_presentation_form(ch) else ch)
    return "".join(out)


def round_trip(visual):
    """Reproduce a stored cue from its unshaped form; used by --check."""
    return shape(unshape(visual))


def _selftest():
    # U+0622 ALEF WITH MADDA, U+0647 HEH, U+0644 LAM, U+0627 ALEF ... plus punctuation.
    logical = "\u0622\u0647\u060c \u0644\u0642\u062f \u0627\u0643\u062a\u0634\u0641\u0648\u0646\u064a!"
    shaped = shape(logical)
    assert has_arabic(shaped), "shape() produced no Arabic"
    # Every Arabic *letter* must come out as a presentation form; punctuation such as
    # U+060C ARABIC COMMA and U+061F ARABIC QUESTION MARK stays as itself by design.
    letters = [ch for ch in shaped if is_arabic(ch) and unicodedata.category(ch).startswith("L")]
    assert letters, "shape() produced no Arabic letters"
    stray = [ch for ch in letters if not is_presentation_form(ch)]
    assert not stray, "shape() left base letters unshaped: %r" % "".join(stray)
    back = unshape(shaped)
    assert shape(back) == shaped, "shape/unshape is not stable"
    # a Latin-only name must survive untouched
    assert unshape("Perceval") == "Perceval"
    assert shape("Perceval") == "Perceval"
    print("selftest ok")
    print("  logical:", logical)
    print("  shaped :", shaped, "(%d codepoints)" % len(shaped))
    return 0


def _check(path):
    cues = json.loads(pathlib.Path(path).read_text(encoding="utf-8")).get("cues", {})
    if not cues:
        print("no cues in", path)
        return 1
    ok = bad = 0
    samples = []
    for ev, v in cues.items():
        stored = v.get("text_full", "")
        if not stored.strip():
            continue
        try:
            again = round_trip(stored)
        except Exception:
            bad += 1
            continue
        if again == stored:
            ok += 1
        else:
            bad += 1
            if len(samples) < 3:
                samples.append((ev, stored, again))
    total = ok + bad
    print("round-trip identical: %d / %d (%.2f%%)" % (ok, total, 100.0 * ok / total if total else 0.0))
    for ev, a, b in samples:
        print("  %s" % ev)
        print("    stored :", a[:60])
        print("    redone :", b[:60])
    return 0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--selftest", action="store_true")
    ap.add_argument("--check", default="")
    ap.add_argument("--shape-file", default="")
    ap.add_argument("--unshape-file", default="")
    ap.add_argument("--out", default="")
    args = ap.parse_args()

    if args.selftest:
        return _selftest()
    if args.check:
        return _check(args.check)
    if args.shape_file or args.unshape_file:
        src = pathlib.Path(args.shape_file or args.unshape_file)
        text = src.read_text(encoding="utf-8")
        out = shape(text) if args.shape_file else unshape(text)
        if args.out:
            pathlib.Path(args.out).write_text(out, encoding="utf-8")
            print("wrote", args.out)
        else:
            sys.stdout.reconfigure(encoding="utf-8")
            print(out)
        return 0
    ap.print_help()
    return 2


if __name__ == "__main__":
    raise SystemExit(main())
