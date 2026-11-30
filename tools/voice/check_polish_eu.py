# SPDX-License-Identifier: GPL-3.0-or-later
r"""Mechanical validator for a polished European / Chinese subtitle batch.

Compares Gemini's returned chunk against the source chunk and reports hard
failures (missing lines, width over budget, forbidden terminology, empty text)
separately from warnings (punctuation drift, typography).

Usage:
    python tools/voice/check_polish_eu.py --lang fr
    python tools/voice/check_polish_eu.py --lang de --from 1 --to 8 --diff-out out.md

Exit code 1 if there is any hard failure or a missing line, else 0.
"""
import argparse
import collections
import json
import pathlib
import re
import sys

CHUNKS = pathlib.Path(__file__).resolve().parents[2] / "work" / "voice_pipeline" / "polish_chunks"

# Terms that indicate a regression: another language's name, or the English
# original where the localisation has a fixed equivalent.
FORBIDDEN = {
    "es": [(r"\bDriver\b", "Piloto"), (r"\bAegis\b", "\u00c9gida"), (r"\bArtes\b", "Arte"),
           (r"\bMalos\b", "Mahlos"), (r"\bHerald\b", "Heralda"), (r"\bMOMO(?=s?\b)", "M.O.M.O.")],
    "fr": [(r"\bZeke\b", "Zyk"), (r"\bMalos\b", "Malhos"), (r"\bDriver\b", "Pilote"), (r"\bBlade\b", "Lame"),
           (r"\bMOMO(?=s?\b)", "M.O.M.O.")],
    "de": [(r"\bDriver\b", "Meister"), (r"\bBlade\b", "Klinge"), (r"\bLame\b", "Klinge"),
           (r"\bTheory\b", "Theorie"), (r"\bMOMO(?=s?\b)", "M.O.M.O.")],
    "it": [(r"\bDriver\b", "Ductor"), (r"\bPilota\b", "Ductor"), (r"\bBlade\b", "Gladius"),
           (r"Poppi JS\b", "Poppi \u03b1"), (r"Poppi JK\b", "Poppi QT"), (r"Poppi JD\b", "Poppi QT\u03c0"),
           (r"\bMOMO(?=s?\b)", "M.O.M.O.")],
    "zh_hans": [(r"\u5251\u4e3b", "\u5fa1\u5203\u8005"), (r"\u795e\u5251", "\u5f02\u5203"),
                (r"\u96f7\u514b\u65af", "\u83b1\u514b\u65af"), (r"\u5929\u4e4b\u8056\u76c3", "\u5929\u4e4b\u5723\u676f")],
    "zh_hant": [(r"\u5fa1\u5203\u8005", "\u528d\u4e3b"), (r"\u5f02\u5203", "\u795e\u528d"),
                (r"\u83b1\u514b\u65af", "\u96f7\u514b\u65af"), (r"\u5929\u4e4b\u5723\u676f", "\u5929\u4e4b\u8056\u76c3")],
}

# Characters that only exist in one of the two Chinese scripts.
SIMP_ONLY = "\u5723\u83b1\u5f02\u6218\u8bfa\u53d1\u89c1\u95e8\u95ee\u8bf4\u8fc7\u8fd9\u65f6\u4e2a\u6765\u5bf9\u5f00\u5173\u65e0\u4e66\u8f66\u8f6e\u9a6c\u9e1f\u9c7c\u9f99\u4e1c\u957f\u98ce\u98de\u70b9\u70ed\u6c14\u5e08\u7231\u8bed\u8c01\u8bf7\u8ba9\u8ba4\u8bc6\u8bfb\u542c\u95fb\u5199\u8bdd\u6743\u5934\u9898\u7c7b\u8fb9\u8fd8\u8fdb\u8fdc\u8fd0\u8fde\u9009\u9002"


# Traditional-only counterparts of the list above; used to catch a script mix-up
# in a simplified pack (the reverse direction of the SIMP_ONLY check).
TRAD_ONLY = "\u8056\u840a\u7570\u6230\u8afe\u8c9d\u767c\u898b\u9580\u554f\u8aaa\u904e\u9019\u6642\u500b\u4f86\u5c0d\u958b\u95dc\u7121\u66f8\u8eca\u8f2a\u99ac\u9ce5\u9b5a\u9f8d\u6771\u9577\u89ba\u98a8\u98db\u9ede\u71b1\u6c23\u5e2b\u611b\u8a9e\u8ab0\u8acb\u8b93\u8a8d\u8b58\u8b80\u807d\u805e\u5beb\u8a71\u6b0a\u982d\u984c\u985e\u908a\u9084\u9032\u9060\u904b\u9023\u9078\u9069"


def units(text):
    """Display width in half-width units: CJK / full-width cost 2, everything else 1."""
    n = 0
    for ch in text:
        o = ord(ch)
        wide = (0x2E80 <= o <= 0x9FFF or 0xAC00 <= o <= 0xD7AF
                or 0x3000 <= o <= 0x303F or 0xFF00 <= o <= 0xFF60)
        n += 2 if wide else 1
    return n


def load(path):
    out = []
    for line in path.read_text(encoding="utf-8").splitlines():
        line = line.strip()
        if line:
            out.append(json.loads(line))
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--lang", required=True)
    ap.add_argument("--chunks", default="")
    ap.add_argument("--from", dest="lo", type=int, default=1)
    ap.add_argument("--to", dest="hi", type=int, default=0, help="0 = all returned chunks")
    ap.add_argument("--diff-out", default="")
    ap.add_argument("--max-change-rate", type=float, default=0.40)
    ap.add_argument("--quiet", action="store_true")
    args = ap.parse_args()

    base_dir = pathlib.Path(args.chunks) if args.chunks else CHUNKS / args.lang
    field = args.lang
    rules = FORBIDDEN.get(args.lang, [])
    gem = base_dir / "gemini"

    returned = sorted(gem.glob("*_chunk_*_polished.jsonl")) if gem.is_dir() else []
    nums = []
    for p in returned:
        m = re.search(r"chunk_(\d+)_polished", p.name)
        if m:
            nums.append(int(m.group(1)))
    if not nums:
        print("no polished chunks found under", gem)
        return 1
    lo, hi = args.lo, (args.hi or max(nums))
    nums = [n for n in nums if lo <= n <= hi]

    hard, warn, changed, missing_all, extra_all = [], [], [], [], []
    n = 0
    for i in nums:
        src = base_dir / ("chunk_%02d.jsonl" % i)
        dst = gem / ("%s_chunk_%02d_polished.jsonl" % (args.lang, i))
        if not src.exists() or not dst.exists():
            hard.append((i, "-", "chunk file missing"))
            continue
        base = {r["event"]: r for r in load(src)}
        got = {}
        for r in load(dst):
            ev = r.get("event")
            if ev:
                got[ev] = r
        miss = sorted(set(base) - set(got))
        extra = sorted(set(got) - set(base))
        missing_all += [(i, e) for e in miss]
        extra_all += [(i, e) for e in extra]
        for ev, b in base.items():
            r = got.get(ev)
            if r is None:
                continue
            n += 1
            text = (r.get(field) or "").strip()
            if not text:
                hard.append((i, ev, "empty text"))
                continue
            limit = int(b.get("limit") or 120)
            if units(text) > limit:
                hard.append((i, ev, "too wide: %d > %d" % (units(text), limit)))
            for pat, good in rules:
                if re.search(pat, text):
                    hard.append((i, ev, "forbidden term %s -> use %s" % (pat, good)))
            if args.lang == "zh_hans":
                bad = [c for c in text if c in TRAD_ONLY]
                if bad:
                    hard.append((i, ev, "traditional chars in a simplified pack: %s" % "".join(sorted(set(bad)))))
            elif args.lang == "zh_hant":
                bad = [c for c in text if c in SIMP_ONLY]
                if bad:
                    hard.append((i, ev, "simplified chars in a traditional pack: %s" % "".join(sorted(set(bad)))))
            ja = b.get("ja", "")
            if ja.count("!") + ja.count("\uff01") != text.count("!") + text.count("\uff01"):
                warn.append((i, ev, "exclamation count differs"))
            if ja.count("?") + ja.count("\uff1f") != text.count("?") + text.count("\uff1f"):
                warn.append((i, ev, "question count differs"))
            if args.lang == "fr":
                if re.search(r"[^\s\u00a0?!][!?:]", text):
                    warn.append((i, ev, "missing French space before ! ? :"))
                if re.search(r"\s[,.](?!\d)", text):
                    warn.append((i, ev, "space before , or ."))
            if args.lang == "es":
                if text.count("!") != text.count("\u00a1"):
                    warn.append((i, ev, "unbalanced inverted exclamation"))
                if text.count("?") != text.count("\u00bf"):
                    warn.append((i, ev, "unbalanced inverted question"))
            old = (b.get(field) or "").strip()
            if text != old:
                changed.append((i, ev, b.get("ja", ""), old, text))

    rate = len(changed) / n if n else 0.0
    print("lang              :", args.lang)
    print("chunks            :", len(nums))
    print("lines compared    :", n)
    print("missing / extra   : %d / %d" % (len(missing_all), len(extra_all)))
    print("rewritten lines   : %d (%.1f%%)" % (len(changed), rate * 100))
    print("hard failures     :", len(hard))
    print("warnings          :", len(warn))
    for h in hard[:20]:
        print("  FAIL c%-3d %-26s %s" % h)
    for m in missing_all[:10]:
        print("  MISS c%-3d %s" % m)
    for e in extra_all[:10]:
        print("  EXTRA c%-3d %s" % e)
    if warn and not args.quiet:
        for k, c in collections.Counter(w[2] for w in warn).items():
            print("  warn %-40s %d" % (k, c))
    if rate > args.max_change_rate:
        print("WARNING: %.1f%% rewritten - that looks like re-translation" % (rate * 100))

    if args.diff_out and changed:
        lines = ["# %s polish diff (chunks %02d-%02d)" % (args.lang, min(nums), max(nums)), "",
                 "Lines compared: %d  |  changed: %d  |  hard failures: %d" % (n, len(changed), len(hard)), ""]
        for i, ev, ja, old, new in changed:
            lines += ["## %s (chunk %02d)" % (ev, i), "",
                      "- ja  : %s" % ja, "- old : %s" % old, "- new : %s" % new, ""]
        pathlib.Path(args.diff_out).write_text("\n".join(lines), encoding="utf-8")
        print("diff written to", args.diff_out)

    return 1 if (hard or missing_all or extra_all) else 0


if __name__ == "__main__":
    raise SystemExit(main())
