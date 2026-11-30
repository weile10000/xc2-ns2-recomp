#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Sample the differential-test corpus from the game's own binary instead of from the encoding space.

The differential oracle in third_party/nxrecomp/recomp/oracle/difftest compares the lifter's C++ against a Unicorn
AArch64 reference. Its corpus is a list of instruction SHAPES, each with a few real encodings:

    {"shapes": {"<shape>": {"class": "a57"|"lse", "words": [<uint32>, ...]}}, "samples": N, "seed": S,
     "out_of_scope": {...}}

gen_corpus.py enumerates that set from the encoding space, because when it was written this project had no binary:
"smo-recomp sampled its corpus from the game's binary; there is no binary yet, so this enumerates the encoding
space instead" (gen_corpus.py:4-5). We do have the binary now - the operator's own dump - so this script samples
the corpus from it: every shape the game actually executes, with the encodings it actually executes.

The oracle itself is locked (oracle/LOCKED, oracle/SHA256SUMS): change the code under test, not the tests. So this
lives outside it and only PRODUCES a corpus file; nothing under oracle/ is modified.

    python harvest_corpus.py --out corpus-xc2.json                  # all modules of the dump
    python harvest_corpus.py --modules main --max-per-shape 4 --out corpus-main.json

Prints, and writes next to --out as <out>.report.json:
  - instructions scanned per module, distinct words, distinct shapes;
  - how many of those shapes the synthetic corpus (gen_corpus.py's) already covers;
  - the shapes the game executes that the synthetic corpus does NOT have - the point of the exercise.
"""
import argparse
import json
import os
import re
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, '..', '..'))
NX = os.path.join(REPO, 'third_party', 'nxrecomp', 'recomp')
ORACLE = os.path.join(NX, 'oracle', 'difftest')
sys.path.insert(0, NX)
sys.path.insert(0, ORACLE)

from common import md as mkmd, shape_of               # noqa: E402  (the oracle's own shape rule)
from gen_corpus import LSE, CONTROL, SYSTEM, SVE_RE   # noqa: E402  (the oracle's own declared scope)
from nxrecomp.image import Image                      # noqa: E402

# gen_corpus.py keeps control transfers and system instructions out of the corpus on purpose (CONTROL / SYSTEM: the
# end-to-end oracle covers them, and a branch cannot be compared as one instruction). Pointer authentication is not an
# instruction of the console's CPU. Sampling the binary must apply the same rule, or gen dies on the first br.
PAC = re.compile(r'^(pac|aut|xpac|retab)')

# The module bases the game is linked at (xc2/build/301/lift/<module>/.base holds the same numbers). Only the base
# matters for reading .text out of the NSO; the words themselves are position independent.
BASES = {
    'main': 0x7100000000, 'sdk': 0x7500000000, 'subsdk0': 0x7600000000, 'subsdk1': 0x7640000000,
    'subsdk2': 0x7680000000, 'subsdk3': 0x76C0000000, 'rtld': 0x7700000000,
}


def module_class(i0):
    return 'lse' if LSE.match(i0.mnemonic) else 'a57'


def why_out_of_scope(i0):
    # The oracle's own rule (gen_corpus.py): control transfers and system instructions are out of the corpus, the
    # end-to-end oracle covers the former and hand-written cases the latter; pointer authentication is not an
    # instruction of the console's CPU.
    m = i0.mnemonic
    if m in CONTROL:
        return 'control transfer (the end-to-end oracle covers it)'
    if m in SYSTEM:
        return 'system instruction (whitelisted forms are tested by hand)'
    if PAC.match(m):
        return 'pointer authentication (not an instruction of the console CPU)'
    if SVE_RE.search(i0.op_str):
        return 'SVE / SME'
    return None


def harvest(exefs, modules, max_per_shape, synthetic):
    cap = mkmd()
    shapes = {}
    skipped = {}
    report = {'modules': {}, 'shapes_in_synthetic': 0, 'shapes_missing_from_synthetic': [], 'out_of_scope': skipped}
    seen_words = set()
    for mod in modules:
        path = os.path.join(exefs, mod)
        if not os.path.exists(path):
            print('  %-8s SKIP (no %s)' % (mod, path))
            continue
        base = BASES.get(mod)
        if base is None:
            print('  %-8s SKIP (no base; add it to BASES)' % mod)
            continue
        with open(path, 'rb') as f:
            img = Image.from_nso(f.read(), base, name=mod)
        words = img.words()
        distinct = 0
        unknown = 0
        for w in words:
            if w == 0:
                continue
            if w in seen_words:
                continue
            seen_words.add(w)
            distinct += 1
            ins = list(cap.disasm(struct.pack('<I', w), base))
            if not ins:
                unknown += 1
                continue
            i0 = ins[0]
            key = shape_of(i0)
            why = why_out_of_scope(i0)
            if why:
                skipped.setdefault(why, {}).setdefault(key, 0)
                skipped[why][key] += 1
                continue
            slot = shapes.get(key)
            if slot is None:
                slot = shapes[key] = {'class': module_class(i0), 'words': []}
            if len(slot['words']) < max_per_shape:
                slot['words'].append(w)
        report['modules'][mod] = {'text_bytes': img.text[1], 'instructions': len(words),
                                  'distinct_words': distinct, 'undecodable': unknown}
        print('  %-8s text %6.2f MiB  %8d instructions  %8d distinct words  %6d undecodable  %6d shapes so far'
              % (mod, img.text[1] / 1048576.0, len(words), distinct, unknown, len(shapes)))
    report['shapes_total'] = len(shapes)
    if synthetic:
        with open(synthetic, 'r') as f:
            syn = set(json.load(f)['shapes'].keys())
        report['shapes_in_synthetic'] = len(syn & set(shapes))
        missing = sorted(set(shapes) - syn)
        report['shapes_missing_from_synthetic'] = missing
        report['shapes_unused_by_game'] = len(syn - set(shapes))
    return {'shapes': shapes, 'samples': 0, 'seed': 0, 'out_of_scope': {}}, report


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--exefs', default=os.path.join(REPO, 'xc2', 'game', 'xc2ns301'),
                    help="the dump's ExeFS directory (the modules are the raw NSOs)")
    ap.add_argument('--modules', default='main,sdk,subsdk0,subsdk1,subsdk2,subsdk3,rtld')
    ap.add_argument('--max-per-shape', type=int, default=6,
                    help='encodings kept per shape (the synthetic corpus keeps 6: gen_corpus.PER_SHAPE)')
    ap.add_argument('--out', default=os.path.join(HERE, 'corpus-xc2.json'))
    ap.add_argument('--synthetic', default=os.path.join(ORACLE, 'corpus.json'),
                    help='the synthetic corpus, to report coverage against (empty string to skip)')
    a = ap.parse_args()
    modules = [m.strip() for m in a.modules.split(',') if m.strip()]
    print('sampling the corpus from %s' % a.exefs)
    corpus, report = harvest(a.exefs, modules, a.max_per_shape, a.synthetic or None)
    with open(a.out, 'w') as f:
        json.dump(corpus, f)
    rpath = a.out + '.report.json'
    with open(rpath, 'w') as f:
        json.dump(report, f, indent=1)
    print('\nshapes the game executes: %d   (corpus written to %s)' % (report['shapes_total'], a.out))
    if a.synthetic:
        print('  already in the synthetic corpus: %d' % report['shapes_in_synthetic'])
        print('  MISSING from the synthetic corpus: %d' % len(report['shapes_missing_from_synthetic']))
        print('  synthetic shapes this game never executes: %d' % report.get('shapes_unused_by_game', 0))
        for k in report['shapes_missing_from_synthetic'][:25]:
            print('    %s' % k)
    for why, keys in sorted(report['out_of_scope'].items()):
        print('  left out on purpose (%s): %d shapes' % (why, len(keys)))
    print('report: %s' % rpath)


if __name__ == '__main__':
    main()
