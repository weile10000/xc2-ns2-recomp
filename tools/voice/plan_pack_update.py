# SPDX-License-Identifier: GPL-3.0-or-later
r"""Plan a subtitle-pack update: what is new, what the Japanese text changed, what is untouched.

The Japanese side of a pack moves when a reviewer corrects the transcripts. A translation made
against the old transcripts cannot simply be kept: some lines changed meaning (a misheard technique
name became the real one), and the keys themselves move when event names are corrected. This tool diffs a new ja.json against
the pack that was translated from the old one, classifies every cue, and (optionally) emits
translation batches in the shape tools/voice/translation_pipeline.py merge already accepts.

Usage:
    python tools/voice/plan_pack_update.py --new-ja <r5>/ja.json --old-ja <v1.1>/ja.json         --existing <v1.1>/zh_hans.json --manifest work/voice_pipeline/manifest_mapping_v1.json         --out work/voice_pipeline/plan_zh.json [--emit-batches <dir>] [--lines-per-batch 45]

Outputs work/ (git-ignored) only: it holds game dialogue.
"""
import argparse
import json
import pathlib
import re
import unicodedata

SKIP_GRUNT_KK = {6, 38, 50}
BANTER_KK = {44}


def load(path: pathlib.Path) -> dict:
    return json.loads(path.read_text(encoding="utf-8-sig"))


def normalise(text: str) -> str:
    """Strip everything that is not a letter or a digit, so a punctuation-only edit is not a change."""
    return "".join(ch for ch in text if unicodedata.category(ch)[0] in ("L", "N"))


def classify(new_ja: dict, old_ja: dict, existing: dict) -> tuple[dict, dict]:
    new_cues = new_ja.get("cues", {})
    old_cues = old_ja.get("cues", {})
    have = existing.get("cues", {})

    work: dict[str, dict] = {}
    stats = {"new": 0, "changed": 0, "unchanged": 0, "removed": 0, "no_existing": 0,
             "skipped_grunt": 0}
    for ev, cue in new_cues.items():
        ja_new = cue.get("text_full", "")
        # Priority 3 is dropped when the cue is ingested, so it never reaches the screen: translating
        # it is pure waste.
        if cue.get("priority") == 3:
            stats["skipped_grunt"] += 1
            continue
        if ev not in have:
            stats["new"] += 1
            work[ev] = {"reason": "new", "ja_new": ja_new,
                        "speaker_id": cue.get("speaker_id"), "priority": cue.get("priority")}
            continue
        ja_old = (old_cues.get(ev) or {}).get("text_full", "")
        if not ja_old:
            stats["no_existing"] += 1
            work[ev] = {"reason": "no_old_ja", "ja_new": ja_new,
                        "speaker_id": cue.get("speaker_id"), "priority": cue.get("priority")}
            continue
        if normalise(ja_old) != normalise(ja_new):
            stats["changed"] += 1
            work[ev] = {"reason": "changed", "ja_old": ja_old, "ja_new": ja_new,
                        "existing_text": (have.get(ev) or {}).get("text_full", ""),
                        "speaker_id": cue.get("speaker_id"), "priority": cue.get("priority")}
        else:
            stats["unchanged"] += 1
    stats["removed"] = len(set(old_cues) - set(new_cues))
    return work, stats


def emit_batches(work: dict, manifest: dict, out_dir: pathlib.Path, lines_per_batch: int) -> dict:
    """Speaker-grouped batches in the shape merge accepts: {"translations": [{event, text_full}]}."""
    meta = {e["event"]: e for e in manifest.get("entries", [])}
    by_speaker: dict[int, list[dict]] = {}
    for ev, w in sorted(work.items()):
        m = meta.get(ev, {})
        sp = int(w.get("speaker_id") or m.get("speaker_id") or 0)
        kk = int(m.get("kk") or 0)
        by_speaker.setdefault(sp, []).append({
            "event": ev,
            "kk": kk,
            "reason": w["reason"],
            "ja": w["ja_new"],
            "old_ja": w.get("ja_old", ""),
            "old_target": w.get("existing_text", ""),
        })

    out_dir.mkdir(parents=True, exist_ok=True)
    written = 0
    total = 0
    for sp, rows in sorted(by_speaker.items()):
        for i in range(0, len(rows), lines_per_batch):
            chunk = rows[i:i + lines_per_batch]
            num = i // lines_per_batch + 1
            path = out_dir / f"sp{sp:03d}_{num:02d}.json"
            path.write_text(json.dumps({"speaker_id": sp, "lines": chunk}, ensure_ascii=False, indent=1),
                            encoding="utf-8")
            written += 1
            total += len(chunk)
    return {"batches": written, "lines": total, "speakers": len(by_speaker)}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--new-ja", required=True)
    ap.add_argument("--old-ja", required=True)
    ap.add_argument("--existing", required=True, help="the pack translated from the OLD ja")
    ap.add_argument("--manifest", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--emit-batches", default="")
    ap.add_argument("--lines-per-batch", type=int, default=45)
    args = ap.parse_args()

    new_ja = load(pathlib.Path(args.new_ja))
    old_ja = load(pathlib.Path(args.old_ja))
    existing = load(pathlib.Path(args.existing))

    work, stats = classify(new_ja, old_ja, existing)
    print("classification:", json.dumps(stats, indent=2))
    print("work items:", len(work))

    out = pathlib.Path(args.out)
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(json.dumps({"stats": stats, "work": work}, ensure_ascii=False, indent=1), encoding="utf-8")
    print("wrote", out)

    if args.emit_batches:
        manifest = load(pathlib.Path(args.manifest))
        info = emit_batches(work, manifest, pathlib.Path(args.emit_batches), args.lines_per_batch)
        print("batches:", json.dumps(info, indent=2))


if __name__ == "__main__":
    main()
