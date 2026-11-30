# SPDX-License-Identifier: GPL-3.0-or-later
r"""Resolve official localised speaker names for every VoiceID in a speaker_mapping.jsonl.

The 2026-11-30 community review supplies speaker_mapping.jsonl: one row per candidate VoiceID
carrying structured row references into the game's own tables (chr_links[].name_table/name_row,
enemy_name_chains[].name_row). Those tables are shipped in all four languages under
/bdat/{jp,gb,cn,tw}/common_ms.bdat, so a pack author does not have to translate a speaker name
at all - the game already has an official one.

This tool reads the row references and prints one JSON object per language:
    { "<voice_id>": { "ja": ..., "en": ..., "zh_hans": ..., "zh_hant": ...,
                      "source": "chr_dr_ms:1", "status": "<speaker_mapping status>" } }

Names that are still placeholder rows in the game data are flagged, not silently emitted:
the (kari) marker and the deleted-row marker are detected and reported separately.

Never commit the extracted output; it is game text. Write it under work/.
"""
import argparse
import json
import pathlib
import sys

SCRIPT_DIR = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(SCRIPT_DIR))
import extract_bdat_speakers as ebs

# Language code in /bdat/<code>/common_ms.bdat -> pack language key
BDAT_LANG = {"jp": "ja", "gb": "en", "cn": "zh_hans", "tw": "zh_hant",
             "kr": "ko", "fr": "fr", "ge": "de", "it": "it", "sp": "es"}

PLACEHOLDER_MARKS = ("\u4eee", "\u524a\u9664")  # (kari) provisional marker, (sakujo) deleted row


def load_lang_tables(romfs: pathlib.Path, langs: dict[str, str]) -> dict[str, dict]:
    want = {f"/bdat/{code}/common_ms.bdat" for code in langs}
    idx = ebs.load_arh_subset(romfs, want)
    missing = want - set(idx)
    if missing:
        raise SystemExit(f"missing language tables: {sorted(missing)}")
    out = {}
    for code in langs:
        blob = ebs.read_ard_file(romfs / "bf2.ard", idx[f"/bdat/{code}/common_ms.bdat"])
        out[code] = ebs.parse_bdat_container(blob)
    return out


def table_reader(tables: dict, table_name: str):
    if table_name not in tables:
        return None
    d, base = tables[table_name]
    top, cnt, cols, get_val = ebs.read_table_rows(d, base)
    if "name" not in cols:
        return None
    return cnt, get_val


def pick_reference(row: dict) -> tuple[str, int] | None:
    """Return (table_name, one_based_row) from a speaker_mapping row, or None."""
    for link in row.get("chr_links") or []:
        t = link.get("name_table")
        r = link.get("name_row")
        if t and isinstance(r, int) and r > 0:
            return t, r
    for chain in row.get("enemy_name_chains") or []:
        r = chain.get("name_row")
        if isinstance(r, int) and r > 0:
            return "fld_enemyname", r
    return None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--romfs", required=True, help="Path to romfs-301")
    ap.add_argument("--speaker-mapping", required=True, help="speaker_mapping.jsonl from the review")
    ap.add_argument("--out", required=True, help="Output JSON path (under work/)")
    ap.add_argument("--check-ids", nargs="*", type=int, default=[], help="Print these VoiceIDs for eyeballing")
    args = ap.parse_args()

    romfs = pathlib.Path(args.romfs)
    print("Loading /bdat/<lang>/common_ms.bdat for jp, gb, cn, tw...")
    tables = load_lang_tables(romfs, BDAT_LANG)

    rows = []
    for line in pathlib.Path(args.speaker_mapping).read_text(encoding="utf-8-sig").splitlines():
        line = line.strip()
        if line:
            rows.append(json.loads(line))
    print(f"speaker_mapping rows: {len(rows)}")

    resolved: dict[str, dict] = {}
    stats = {"resolved": 0, "no_reference": 0, "table_missing": 0, "row_out_of_range": 0,
             "placeholder": 0, "partial": 0}
    problems = []

    for row in rows:
        vid = str(row.get("voice_id"))
        ref = pick_reference(row)
        entry = {"status": row.get("status", ""), "reason": row.get("reason", ""),
                 "cue_count": row.get("cue_count", 0), "in_jp_export": row.get("in_jp_export")}
        if not ref:
            stats["no_reference"] += 1
            entry["source"] = None
            entry["ja"] = row.get("jp_name", "")
            problems.append((vid, "no_reference", row.get("jp_name", "")))
            resolved[vid] = entry
            continue
        table_name, name_row = ref
        entry["source"] = f"{table_name}:{name_row}"
        got = {}
        for code, key in BDAT_LANG.items():
            rd = table_reader(tables[code], table_name)
            if rd is None:
                stats["table_missing"] += 1
                continue
            cnt, get_val = rd
            if name_row > cnt:
                stats["row_out_of_range"] += 1
                continue
            try:
                got[key] = get_val(name_row - 1, "name")
            except Exception as exc:  # noqa: BLE001 - report, never crash a whole pack on one row
                problems.append((vid, f"read_error:{code}:{exc}", ""))
        entry.update(got)
        langs_ok = len(got)
        if langs_ok == len(BDAT_LANG):
            stats["resolved"] += 1
        elif langs_ok:
            stats["partial"] += 1
        if any(m in v for v in got.values() for m in PLACEHOLDER_MARKS):
            stats["placeholder"] += 1
            problems.append((vid, "placeholder", " / ".join(f"{k}={v}" for k, v in got.items())))
        resolved[vid] = entry

    out_path = pathlib.Path(args.out)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    payload = {"summary": stats, "languages": list(BDAT_LANG.values()), "speakers": resolved,
               "problems": problems}
    out_path.write_text(json.dumps(payload, ensure_ascii=False, indent=2), encoding="utf-8")
    print(f"Wrote {out_path}")
    print("Summary:", json.dumps(stats, indent=2))

    if args.check_ids:
        print("\n--- spot check ---")
        for vid in args.check_ids:
            print(" ", vid, json.dumps(resolved.get(str(vid), {}), ensure_ascii=False))

    if problems:
        print(f"\n{len(problems)} rows need a human look:")
        for vid, why, detail in problems[:20]:
            print(f"  {vid:>4}  {why:24s} {detail}")


if __name__ == "__main__":
    main()
