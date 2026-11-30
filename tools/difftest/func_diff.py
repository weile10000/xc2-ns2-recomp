#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Function-level differential test: run REAL lifted functions from this game's code against Unicorn.

The instruction-level oracle (oracle/difftest) compares one instruction at a time. It cannot see how instructions
interact inside a function: flags carried across a branch, a shift whose amount came from an earlier result, a
conditional select that depends on a compare three instructions back. This harness closes that gap for the slices we
can test without a full guest environment.

Two pools, because they need different state:

  --pool pure  leaf, straight-line, NO guest memory, no vector register. The only inputs are x0..x30, SP and NZCV, so
               the registers can be fully random.
  --pool mem   leaf, straight-line, guest memory allowed, no vector register. A function reads and writes through its
               registers, so the registers must be address-shaped: every one of them points into a mapped window, and
               both sides are given the same window bytes. After the call the window's CRC is compared too, so a store
               to the wrong address shows up even when no register changes.

Lifted side: the function bodies are EXTRACTED VERBATIM from the lift output (xc2/build/<ver>/lift/<module>/c_*.cpp),
so what runs is the code that ships, not a re-lift. They are compiled with func_host.cpp, which supplies the runtime
symbols the lifted code calls and runs each case under SEH.

Reference side: Unicorn (Cortex-A57) with the module image mapped at its guest base, the same registers and the same
window, PC = entry, LR = a sentinel the emulator stops at.

A case where BOTH sides fault is reported as SKIP, not as a failure: an unmapped read is a host access violation on one
side and a UcError on the other, so "both faulted" is the only fair reading.

    python func_diff.py --pool pure --n 500
    python func_diff.py --pool mem  --n 500
"""
import argparse
import json
import os
import random
import re
import struct
import subprocess
import sys
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, '..', '..'))
NX = os.path.join(REPO, 'third_party', 'nxrecomp', 'recomp')
sys.path.insert(0, NX)

from nxrecomp.image import Image                       # noqa: E402

BASES = {'main': 0x7100000000, 'sdk': 0x7500000000, 'subsdk0': 0x7600000000, 'subsdk1': 0x7640000000,
         'subsdk2': 0x7680000000, 'subsdk3': 0x76C0000000, 'rtld': 0x7700000000}
SENTINEL = 0x7107FFF000            # LR: the emulator stops when PC reaches it; never executed
BUDGET = 200000                    # instructions per case before we call it a runaway
WIN_BASE = 0x10000000              # must match func_host.cpp
WIN_SIZE = 0x80000                 # 512 KiB
BAND_LO = 0x1000                   # registers land in [WIN_BASE+0x1000, WIN_BASE+0x2000): small in absolute terms, so
BAND_MASK = 0xFFF                  # a scaled index (lsl #3 / #4) still lands inside the window

IN_REC = struct.Struct('<Q 31Q Q 512s I')          # 780 bytes, must match func_host.cpp
OUT_REC = struct.Struct('<I 31Q Q 512s I I Q I')   # 792 bytes
SENTINEL_IMPORT = 0x20000000        # a page of per-import sentinels; must match nothing else in the harness
IMPORT_SLOT = 0x10
NO_IMPORT = 0xFFFFFFFF

CALL_RE = re.compile(r'\bf_[0-9a-f]+\(c\)|call_indirect\(|host_import\(|guest_|nx_site_|nx_hook_|fps_c')
MEM_RE = re.compile(r'\b(rd8|rd16|rd32|rd64|rdv|wr8|wr16|wr32|wr64|wrv|stx8|stx16|stx32|stx64|stx128|ldxr|ldxp128|stxp)\b')
VEC_RE = re.compile(r'c->v\[')


def has_backward_jump(body):
    """A loop. The reference stops at its instruction budget, but the host has no such thing - it would hang - so a
    function with a backward branch is out until there is a step budget on that side too."""
    label_line = {}
    for i, l in enumerate(body.splitlines()):
        m = re.match(r'L_([0-9a-f]+):', l.strip())
        if m:
            label_line[m.group(1)] = i
    for i, l in enumerate(body.splitlines()):
        for t in re.findall(r'goto L_([0-9a-f]+);', l):
            if label_line.get(t, 10 ** 9) <= i:
                return True
    return False


CALL_TARGET_RE = re.compile(r'\bf_([0-9a-f]+)\(c\)')


def _read_functions(lift_dir):
    """-> {addr: (file, start_line, end_line, text)} for every lifted function in the directory."""
    funcs = {}
    for name in sorted(f for f in os.listdir(lift_dir) if f.endswith('.cpp')):
        with open(os.path.join(lift_dir, name), 'r', encoding='utf-8', errors='replace') as f:
            lines = f.readlines()
        starts = [i for i, l in enumerate(lines) if l.startswith('void f_') or l.startswith('NX_OPTNONE void f_')]
        for k, i in enumerate(starts):
            end = starts[k + 1] if k + 1 < len(starts) else len(lines)
            m = re.search(r'void (f_([0-9a-f]+))\(Ctx \*__restrict c\)', lines[i])
            if not m:
                continue
            # A one-line body ("void f_x(Ctx *c) { f_y(c); }") has no line that is just a brace.
            close = [j for j, l in enumerate(lines[i:end]) if l.rstrip('\r\n') == '}']
            last = close[-1] if close else max(0, end - i - 1)
            funcs[int(m.group(2), 16)] = (name, i, i + last + 1, ''.join(lines[i:i + last + 1]))
    return funcs


def _plain(text):
    """No indirect call, no import, no guest hook: everything it does is either its own code or a direct call."""
    return not ('call_indirect(' in text or 'host_import(' in text or 'guest_' in text
                or 'nx_site_' in text or 'nx_hook_' in text or 'fps_c' in text)


def _stub(text):
    """A PLT stub: one host_import and nothing else. This is where an import call becomes observable, and the only
    place the two sides can be stopped at the same point."""
    return ('host_import(' in text and not CALL_TARGET_RE.search(text)
            and 'call_indirect(' not in text and 'guest_' not in text)


def _fits(text, pool, allow_ctl, allow_vec):
    if not allow_vec and VEC_RE.search(text):
        return False
    has_mem = bool(MEM_RE.search(text))
    if pool == 'pure' and has_mem:
        return False
    if pool == 'mem' and not has_mem:
        return False
    if not allow_ctl:
        if 'goto ' in text or 'switch (' in text or 'while (' in text:
            return False
    elif has_backward_jump(text):
        return False
    stmts = sum(1 for l in text.splitlines() if l.strip().endswith(';')
                and not l.strip().startswith('c->fn =') and l.strip() != 'return;')
    return stmts >= 2


def closure_of(addr, funcs, cap=3):
    """Every function reachable from addr by direct calls, or None if the tree is not usable.

    Not usable means: it reaches something not plain (an import, an indirect call, a guest hook), it is deeper than
    the cap, or it recurses. Recursion is excluded because a mistake in the closure is hardest to see there."""
    def walk(a, path, depth):
        if depth > cap:
            return None
        text = funcs[a][3]
        if _stub(text):
            return {a}                       # an import: the run stops here, there is nothing past it
        if not _plain(text):
            return None
        if depth > 0 and has_backward_jump(text):
            # The entry was checked by _fits, but a CALLEE with a backward branch is a loop, and the host has no
            # instruction budget - it would hang instead of failing. That hung the first recursive-closure run.
            return None
        out = {a}
        for t in {int(x, 16) for x in CALL_TARGET_RE.findall(text)}:
            if t not in funcs:
                return None
            if t in path:
                # A cycle. Skipping it instead of refusing it compiles a function that calls itself, and the host then
                # recurses until the stack dies - a stack overflow is not catchable by SEH, so the whole process (and
                # with it the batch) went down. That is exactly what happened before this check existed.
                return None
            sub = walk(t, path | {a}, depth + 1)
            if sub is None:
                return None
            out |= sub
        return out

    return walk(addr, set(), 0)


def census(lift_dir, pool, allow_ctl=False, allow_vec=False, closure=False, depth=3):
    """-> ([(file, addr, start_line, end_line, statements, targets)], {addr: (file, a, b, text)}).

    closure=False: leaf functions only - nothing to call.
    closure=True : functions whose every direct call goes to a leaf that passes the same filters, so the callee can be
    extracted alongside the caller and both sides run it. A call to a function that itself calls something is out: the
    callee would then need its own closure, and that is the next step, not this one.
    """
    funcs = _read_functions(lift_dir)
    leaves = {a for a, (_f, _s, _e, t) in funcs.items()
              if _plain(t) and not CALL_TARGET_RE.search(t) and _fits(t, pool, allow_ctl, allow_vec)}
    out = []
    for a, (name, start, end, text) in funcs.items():
        if not _plain(text) or not _fits(text, pool, allow_ctl, allow_vec):
            continue
        targets = tuple(sorted({int(t, 16) for t in CALL_TARGET_RE.findall(text)}))
        if closure:
            if not targets:
                continue
            full = closure_of(a, funcs, depth)
            if full is None:
                continue
            targets = tuple(sorted(full - {a}))
        elif targets:
            continue
        stmts = sum(1 for l in text.splitlines() if l.strip().endswith(';')
                    and not l.strip().startswith('c->fn =') and l.strip() != 'return;')
        out.append((name, a, start, end, stmts, targets))
    return out, funcs


def sample(pool, n, seed):
    """Stratified by size, so a pool of three-statement getters does not make the pass rate look better than it is."""
    rng = random.Random(seed)
    bands = [(2, 6), (7, 20), (21, 10 ** 9)]
    per = max(1, n // len(bands))
    picked = []
    for lo, hi in bands:
        cand = [p for p in pool if lo <= p[4] <= hi]
        rng.shuffle(cand)
        picked += cand[:per]
    if len(picked) < n:
        rest = [p for p in pool if p not in picked]
        rng.shuffle(rest)
        picked += rest[:n - len(picked)]
    return picked[:n]


def extract(entries, funcs):
    """The selected functions PLUS every leaf they call: the callee is compiled in, so both sides run it for real.

    Nothing is stubbed. A stub would make the lifted side skip work the reference still does, which is a guaranteed
    false difference - the opposite of what this harness is for."""
    parts, table, emitted = [], [], set()
    for _name, addr, _a, _b, _s, targets in entries:
        for a in (addr,) + tuple(targets):
            if a in emitted:
                continue
            if a not in funcs:
                raise RuntimeError('callee f_%x of f_%x is not in the lift output' % (a, addr))
            name, start, end, text = funcs[a]
            if not text.rstrip().endswith('}'):
                raise RuntimeError('could not slice %s from %s' % (hex(a), name))
            emitted.add(a)
            parts.append('// from lift/%s\n%s' % (name, text))
        table.append('  { 0x%xULL, f_%x },' % (addr, addr))
    # The lift output gets its prototypes from the generated funcs.h; a hand-built translation unit has to declare them
    # itself, or a caller emitted before its callee does not compile.
    decls = '\n'.join('void f_%x(Ctx *__restrict c);' % a for a in sorted(emitted))
    return decls + '\n\n' + '\n'.join(parts), '\n'.join(table)


def build(gen_cpp, exe, nx_env):
    cmd = ['clang-cl', '/nologo', '/std:c++20', '/O2', '/MT', '/EHsc', '/W3', '/DNOMINMAX',
           '/I' + os.path.join(NX, 'include'), gen_cpp, os.path.join(HERE, 'func_host.cpp'), '/Fe:' + exe]
    r = subprocess.run(['cmd', '/c', nx_env] + cmd, capture_output=True, text=True)
    if r.returncode != 0:
        print(r.stdout[-4000:])
        print(r.stderr[-4000:])
        raise SystemExit('compile failed')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--exefs', default=os.path.join(REPO, 'xc2', 'game', 'xc2ns301'))
    ap.add_argument('--lift', default=os.path.join(REPO, 'xc2', 'build', '301', 'lift', 'main'))
    ap.add_argument('--module', default='main')
    ap.add_argument('--pool', choices=['pure', 'mem'], default='pure')
    ap.add_argument('--allow-ctl', action='store_true', help='allow control flow (no backward branches: no loops)')
    ap.add_argument('--allow-vec', action='store_true', help='allow vector registers')
    ap.add_argument('--closure', action='store_true',
                    help='also test functions that call leaves: the callee is extracted and both sides run it')
    ap.add_argument('--depth', type=int, default=3, help='how deep the extracted call tree may go (with --closure)')
    ap.add_argument('--n', type=int, default=20)
    ap.add_argument('--seed', type=int, default=1)
    ap.add_argument('--work', default=os.path.join(REPO, 'work', 'difftest-func'))
    ap.add_argument('--nx-env', default=os.path.join(NX, 'scripts', 'nx_env.cmd'))
    ap.add_argument('--json-out', default='')
    a = ap.parse_args()
    os.makedirs(a.work, exist_ok=True)

    print('censusing %s (pool %s) ...' % (a.lift, a.pool))
    pool, all_funcs = census(a.lift, a.pool, a.allow_ctl, a.allow_vec, a.closure, a.depth)
    print('  testable pool: %d functions (ctl=%s vec=%s closure=%s depth=%d)' % (len(pool), a.allow_ctl, a.allow_vec, a.closure, a.depth))
    if not pool:
        raise SystemExit('empty pool')
    entries = sample(pool, a.n, a.seed)
    print('  sampled %d: %s' % (len(entries), ', '.join('f_%x' % e[1] for e in entries[:6]) + (' ...' if len(entries) > 6 else '')))

    body, table = extract(entries, all_funcs)
    gen = os.path.join(a.work, 'gen_func.cpp')
    with open(gen, 'w', encoding='utf-8') as f:
        f.write('// generated by func_diff.py\n#include <nxrecomp/cxx.h>\n\n')
        f.write(body)
        f.write('\nextern "C" const FnEntry funcs[] = {\n%s\n};\nextern "C" const int func_count = %d;\n' % (table, len(entries)))
    exe = os.path.join(a.work, 'func_host.exe')
    print('compiling ...')
    build(gen, exe, a.nx_env)

    # ---- the guest window: one byte image, given to both sides ------------------------------------------------
    # The window's contents are ADDRESS-SHAPED too: every 8-byte word points back into the window. Random bytes make
    # any load-then-use-as-pointer chase a wild address, which faults on both sides and reads as a skip - the first
    # version of this skipped 57% of the pool for exactly that reason. Pointer chains now stay inside the window, so
    # the function gets to run and be compared. The low 19 bits still vary, so arithmetic on the loaded values is real.
    rng = random.Random(a.seed * 104729 + 7)
    if a.pool == 'mem':
        mem = b''.join(struct.pack('<Q', WIN_BASE + BAND_LO + ((rng.getrandbits(12) & BAND_MASK) & ~7))
                       for _ in range(WIN_SIZE // 8))
    else:
        mem = bytes(WIN_SIZE)
    memfile = os.path.join(a.work, 'mem.bin')
    with open(memfile, 'wb') as f:
        f.write(mem)
    mem_crc = zlib.crc32(mem) & 0xffffffff

    # ---- states ---------------------------------------------------------------------------------------------
    rng = random.Random(a.seed * 7919 + 17)
    states, recs = [], []
    for _name, addr, _a, _b, _s, _tg in entries:
        if a.pool == 'mem':
            # 8-byte aligned: AArch64 requires natural alignment for exclusive accesses (ldaxr/stlxr, and the host
            # atomics the lifter emits for them), and Unicorn faults on a misaligned one where the host does not. An
            # unaligned band turned that into a fake "the reference faulted" difference.
            x = [WIN_BASE + BAND_LO + ((rng.getrandbits(12) & BAND_MASK) & ~7) for _ in range(30)]
            sp = WIN_BASE + 0x60000 + (rng.getrandbits(12) & 0xff0)
        else:
            x = [rng.getrandbits(64) for _ in range(30)]
            sp = WIN_BASE + 0x60000
        x.append(SENTINEL)                      # LR: the return address both sides must see
        v = b''.join(struct.pack('<I', rng.getrandbits(32)) for _ in range(128))
        nzcv = rng.getrandbits(4)
        states.append((addr, x, sp, v, nzcv))
        recs.append(IN_REC.pack(addr, *x, sp, v, nzcv))
    inp = os.path.join(a.work, 'in.bin')
    outp = os.path.join(a.work, 'out.bin')
    with open(inp, 'wb') as f:
        f.write(b''.join(recs))
    # The module image, so the host maps what the game maps (a function may read its own rodata through adrp + a
    # literal load). RELATIVE relocations are applied to the copy, exactly as the loader does: an NSO's raw bytes are
    # unrelocated, so a data pointer would otherwise be a wild address that BOTH sides chase into an unmapped page -
    # which reads as a skip and hides the function. The real runtime relocates; so must the harness.
    with open(os.path.join(a.exefs, a.module), 'rb') as f:
        img = Image.from_nso(f.read(), BASES[a.module], name=a.module)
    rel = bytearray(img.mem)
    nrel = 0
    for off, info, addend in img.relocs():
        if (info & 0xffffffff) == 0x403:
            struct.pack_into('<Q', rel, off, (img.base + addend) & 0xFFFFFFFFFFFFFFFF)
            nrel += 1
    # Every import's JUMP_SLOT gets its own sentinel address. The guest PLT stub is adrp/ldr/br x16, so the branch lands
    # on that sentinel and the run stops there - which is where the lifted side stops too, because its stub calls
    # host_import. That is the only point at which a function that calls into a service can be compared at all.
    nimp = 0
    import_slots = {}
    for off, info, addend in img.jmprel():
        if (info & 0xffffffff) == 0x402:                     # R_AARCH64_JUMP_SLOT
            sym = info >> 32
            struct.pack_into('<Q', rel, off, SENTINEL_IMPORT + sym * IMPORT_SLOT)
            import_slots[sym] = off
            nimp += 1
    # The module's .bss sits after the image bytes and is part of the mapping the loader makes. Without it every
    # function that touches a module global faults just past the end of the file - which is exactly what the first
    # version did, and it read as a skip.
    # The .bss follows the image bytes and is part of the mapping the loader makes (10.9 MiB for main). Using the
    # tuple's first element as an end offset is wrong - it is not one - and silently mapped nothing, so every function
    # touching a module global faulted just past the end of the file and read as a skip.
    bss_size = getattr(img, 'bss', (0, 0))[1] or 0
    img_span = len(rel) + bss_size
    img_bytes = bytes(rel) + bytes(bss_size)
    print('  relocations applied: %d; %d import slots sentinel-bound; image %d KiB + bss %d KiB = %d KiB mapped'
          % (nrel, nimp, len(rel) // 1024, (img_span - len(rel)) // 1024, img_span // 1024))
    imgfile = os.path.join(a.work, 'img.bin')
    with open(imgfile, 'wb') as f:
        f.write(img_bytes)
    img_size = (len(img_bytes) + 0xFFF) & ~0xFFF
    # Chunked: one case that takes the host process down (an unhandled stack overflow, a crash inside the unwinder)
    # would otherwise lose the whole batch and say nothing about which case did it. With chunks the loss is bounded
    # and the failing chunk is named.
    CHUNK = 50
    raw = b''
    crashed = set()
    for base in range(0, len(recs), CHUNK):
        part = recs[base:base + CHUNK]
        with open(inp, 'wb') as f:
            f.write(b''.join(part))
        r = subprocess.run([exe, inp, outp, memfile, imgfile, '%x' % BASES[a.module], '%x' % img_size],
                           capture_output=True, text=True)
        if r.returncode != 0:
            print('  chunk at %d..%d: the host process died (%d cases lost)'
                  % (base, base + len(part) - 1, len(part)))
            crashed.update(range(base, base + len(part)))
            raw += OUT_REC.pack(3, *([0] * 31), 0, bytes(512), 0, 0, 0, NO_IMPORT) * len(part)
            continue
        with open(outp, 'rb') as f:
            raw += f.read()

    def unpack_out(i):
        r = OUT_REC.unpack_from(raw, i * OUT_REC.size)      # struct returns one flat tuple
        return r[0], list(r[1:32]), r[32], r[33], r[34], r[35], r[36], r[37]
    host = [unpack_out(i) for i in range(len(states))]

    # ---- reference side --------------------------------------------------------------------------------------
    from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UcError
    from unicorn import arm64_const as A

    nzcv_reg = getattr(A, 'UC_ARM64_REG_NZCV', None)
    if nzcv_reg is None:
        raise SystemExit('this unicorn has no UC_ARM64_REG_NZCV')

    def xreg(i):
        return getattr(A, 'UC_ARM64_REG_X%d' % i) if i < 29 else getattr(A, 'UC_ARM64_REG_X29' if i == 29 else 'UC_ARM64_REG_X30')

    results = []
    for idx, (addr, x, sp, v, nzcv) in enumerate(states):
        # MAX, not the default: the game uses ARMv8.1 LSE atomics (ldadd and friends), which an A57 model refuses -
        # that faulted the reference on a function the lifted side ran fine, and read as "one side faulted". CPACR_EL1
        # enables FP/SIMD, which the oracle's own harness also has to set.
        uc = Uc(UC_ARCH_ARM64, UC_MODE_ARM, cpu=A.UC_CPU_ARM64_MAX)
        uc.reg_write(A.UC_ARM64_REG_CPACR_EL1, 0x300000)
        uc.mem_map(BASES[a.module], img_size)
        uc.mem_write(BASES[a.module], img_bytes)
        uc.mem_map(WIN_BASE, WIN_SIZE)
        uc.mem_write(WIN_BASE, mem)
        # One sentinel every IMPORT_SLOT bytes for every symbol index in the module (433 here, so a 4 KiB page was
        # short: an import past slot 256 landed outside it and the reference faulted instead of stopping).
        uc.mem_map(SENTINEL_IMPORT, 0x10000)
        hit = {'import': NO_IMPORT}

        def stop_on_import(u, address, size, user):
            if SENTINEL_IMPORT <= address < SENTINEL_IMPORT + 0x10000:
                hit['import'] = (address - SENTINEL_IMPORT) // IMPORT_SLOT
                u.emu_stop()

        # A block hook, not a code hook: the block hook fires once per basic block instead of once per instruction, and
        # the sentinel is always the start of a block (the stub branches straight to it).
        from unicorn import UC_HOOK_BLOCK
        uc.hook_add(UC_HOOK_BLOCK, stop_on_import)
        for i in range(31):
            uc.reg_write(xreg(i), x[i])
        uc.reg_write(A.UC_ARM64_REG_SP, sp)
        for i in range(32):
            uc.reg_write(getattr(A, 'UC_ARM64_REG_Q%d' % i), int.from_bytes(v[i * 16:(i + 1) * 16], 'little'))
        uc.reg_write(nzcv_reg, nzcv << 28)          # PSTATE.NZCV is bits 31..28 of the flag register
        uc.reg_write(xreg(30), SENTINEL)
        st = 0
        try:
            uc.emu_start(addr, SENTINEL, count=BUDGET)
        except UcError:
            st = 1
        if st == 0:
            rx = [uc.reg_read(xreg(i)) for i in range(31)]
            rsp = uc.reg_read(A.UC_ARM64_REG_SP)
            rv = b''.join(int(uc.reg_read(getattr(A, 'UC_ARM64_REG_Q%d' % i))).to_bytes(16, 'little') for i in range(32))
            rn = (uc.reg_read(nzcv_reg) >> 28) & 0xf
            rm = zlib.crc32(uc.mem_read(WIN_BASE, WIN_SIZE)) & 0xffffffff
        else:
            rx, rsp, rv, rn, rm = None, None, None, None, None
        results.append((st, rx, rsp, rv, rn, rm, hit['import'] if st == 0 else NO_IMPORT))

    # ---- compare ---------------------------------------------------------------------------------------------
    same = skip = diff = 0
    fails = []
    skips = {'in window': 0, 'in image': 0, 'elsewhere': 0, 'no address': 0}
    skip_examples = []
    for idx, (_name, addr, _a, _b, stmts, _tg) in enumerate(entries):
        hs, hx, hsp, hv, hn, hcrc, hfault, himp = host[idx]
        rs, rx, rsp, rv, rn, rcrc, rimp = results[idx]
        if hs == 3:
            diff += 1
            fails.append((addr, stmts, 'the host process died on this case'))
            continue
        if hs == 1 and rs == 1:
            skip += 1
            # Where the lifted side faulted: inside the window/image means our own environment is short, outside means
            # the function chased a value that is not an address (both sides then fault, which is the honest answer).
            if WIN_BASE <= hfault < WIN_BASE + WIN_SIZE:
                skips['in window'] += 1
            elif BASES[a.module] <= hfault < BASES[a.module] + img_size:
                skips['in image'] += 1
            elif hfault == 0:
                skips['no address'] += 1
            else:
                skips['elsewhere'] += 1
                if len(skip_examples) < 8:
                    skip_examples.append((addr, stmts, hfault))
            continue
        if hs != rs:
            diff += 1
            # Say enough to diagnose it next time: where the lifted side faulted, and where the reference ended.
            fails.append((addr, stmts, 'one side faulted: lifted=%d%s reference=%d%s'
                          % (hs, (' at %016x' % hfault) if hs == 1 else '',
                             rs, (' (stopped at import %d)' % rimp) if (rs == 0 and rimp != NO_IMPORT) else '')))
            continue
        bad = []
        # Where the run ended is part of the answer: if the lifted side reached an import and the reference returned,
        # the two sides took different paths through the function and nothing after that is comparable.
        if himp != rimp:
            bad.append('ended differently: lifted=%s reference=%s'
                       % ('returned' if himp == NO_IMPORT else 'import %d' % himp,
                          'returned' if rimp == NO_IMPORT else 'import %d' % rimp))
        # x16/x17 are the PLT scratch registers (AAPCS IP0/IP1): the real stub is adrp/ldr/br x16, so the reference has
        # the GOT address in x16 and the sentinel in x17 at the stop, while the lifted stub is a single host_import call
        # that never touches them. Comparing them at an import stop compares the two stubs, not the code under test.
        skip_regs = {16, 17} if himp != NO_IMPORT else set()
        for i in range(31):
            if i in skip_regs:
                continue
            if hx[i] != rx[i]:
                bad.append('x%d lifted=%016x reference=%016x' % (i, hx[i], rx[i]))
        if hsp != rsp:
            bad.append('sp lifted=%016x reference=%016x' % (hsp, rsp))
        if bytes(hv) != bytes(rv):
            bad.append('v registers differ')
        if (hn & 0xf) != (rn & 0xf):
            bad.append('nzcv lifted=%x reference=%x' % (hn & 0xf, rn & 0xf))
        if a.pool == 'mem' and hcrc != rcrc:
            bad.append('memory window differs: lifted=%08x reference=%08x (untouched=%08x)' % (hcrc, rcrc, mem_crc))
        if bad:
            diff += 1
            fails.append((addr, stmts, '; '.join(bad[:4])))
        else:
            same += 1

    total = len(entries)
    print('')
    n_import = sum(1 for r in results if r[6] != NO_IMPORT)
    print('pool=%s  functions: %d   identical: %d   different: %d   skipped (both faulted): %d   stopped at an import: %d'
          % (a.pool, total, same, diff, skip, n_import))
    if skip:
        print('  skips by where the lifted side faulted: %s'
              % ', '.join('%s %d' % (k, v) for k, v in sorted(skips.items()) if v))
    for addr, stmts, fault in skip_examples:
        print('  SKIP f_%x (%d stmts): lifted side faulted at %016x' % (addr, stmts, fault))
    for addr, stmts, why in fails[:20]:
        print('  DIFF f_%x (%d stmts): %s' % (addr, stmts, why))
    if a.json_out:
        with open(a.json_out, 'w') as f:
            json.dump({'pool': a.pool, 'total': total, 'identical': same, 'different': diff, 'skipped': skip,
                       'pool_size': len(pool), 'seed': a.seed,
                       'failures': [{'addr': hex(ad), 'stmts': s, 'why': w} for ad, s, w in fails]}, f, indent=1)
    return 1 if diff else 0


if __name__ == '__main__':
    sys.exit(main())
