# The differential oracle, wired to this game

`third_party/nxrecomp/recomp/oracle/difftest` compares the lifter's C++ against a Unicorn AArch64 reference over a
corpus of instruction shapes: for every case both sides start from the same pseudo-random `Ctx` and the same memory,
and the result (x0..x30, SP, v0..v31 bit-exact, NZCV, TPIDR/TPIDRRO, FPCR, a 0x13000-byte memory window) is compared.

Its corpus generator says in its own header that upstream sampled that corpus **from the game's binary**, and that
this project could not, because at the time there was no binary:

> smo-recomp sampled its corpus from the game's binary; there is no binary yet, so this enumerates the encoding space
> instead  --  `gen_corpus.py:4-5`

We have the binary now (the operator's own dump). `harvest_corpus.py` samples the corpus from it, so the oracle runs
on the encodings this game actually contains instead of on the encoding space.

Nothing under `oracle/` is modified: that directory is locked (`oracle/LOCKED`, `oracle/SHA256SUMS`), and
`difftest.py --corpus <path>` already takes the corpus as an argument.

## Run it

```powershell
. $env:XC2_ENV                                                     # a script that puts cmake, ninja, clang-cl, uv on PATH
pwsh -File tools/difftest/run-difftest.ps1                          # sample from the dump, then gen/build/check
pwsh -File tools/difftest/run-difftest.ps1 -Corpus synthetic        # the synthetic corpus, as a control
pwsh -File tools/difftest/run-difftest.ps1 -Stage gen               # one stage only
```

Everything it writes goes under `work/difftest/`, which `.gitignore` keeps out of the repository: the venv, the
corpus, the build tree, `tests.json`, `coverage.json`, `bad.json`.

To read one case's registers: `python difftest.py show <index> --work work/difftest`.

## What the script sets up, and why it has to

`run-difftest.ps1` is the entry point because the oracle's own build needs three things a fresh clone does not have.
It creates all of them, idempotently:

| what | why it is not in this repository |
|---|---|
| a Python venv with `capstone`, `unicorn==2.1.4` (the version the oracle targets) and `lz4` (the NSO reader) | dependencies, not sources |
| `recomp/scripts/nx_env.cmd` | `difftest.py` runs every build step as `cmd /c scripts/nx_env.cmd <cmd...>`, and a bare nxrecomp checkout has no such file - so the oracle could not build at all. It must end with `exit /b %ERRORLEVEL%`; a `setlocal` there swallows the child's exit code and makes a failed configure look like a successful one. |
| a `recomp/cmake/clang-cl.cmake` that finds LLVM | upstream hard-codes `C:/Program Files/LLVM/bin`; the script rewrites that path to `$ENV{NX_LLVM_BIN}` and exports it |

Those two files live in `third_party/nxrecomp`, a separate checkout that `.gitignore` excludes from this repository,
so they cannot be committed here and are generated instead. Set `NX_LLVM` to the directory holding `clang-cl.exe`;
without it the script takes the one on PATH and says so when there is none.

## Scope: what the corpus leaves out, and why

`harvest_corpus.py` applies the oracle's own declared scope (`gen_corpus.py`'s `CONTROL`, `SYSTEM`, `SVE_RE`, plus
pointer authentication): control transfers are covered by the end-to-end oracle, system instructions by hand-written
cases, and PAC/SVE are not instructions of the console CPU. The report file records how many shapes each reason
removed, so nothing disappears silently.

## Result on this game (2026-11-29)

| | |
|---|---|
| modules sampled | main, sdk, subsdk0-3, rtld (24.7 MiB of `.text`, 6.47M instructions) |
| distinct words | 989,746 |
| shapes in scope | 1,951 |
| shapes the synthetic corpus already had | 1,925 |
| **shapes the synthetic corpus did not have** | **26** |
| shapes the synthetic corpus has that this game never contains | 9,678 |
| cases generated | 137,166 |
| **identical** | **137,000** |
| different | 166 |

The 166 are all `reference fault: Unhandled CPU exception` - the Unicorn A57 reference cannot execute the
instruction, so there is no reference answer to agree with. They fall in three families, and the first two are in the
game's own code:

| family | cases | note |
|---|---|---|
| `fneg v.8h, v.8h` | 126 | FP16 arithmetic; `gen_corpus.py` declares it out of scope for a Cortex-A57 (ARMv8.0) |
| `ldapr` / `ldaprb` | 38 | ARMv8.3 RCpc acquire loads; also outside the declared A57 scope, and not in the LSE set |
| `stg x, [x]` | 2 | ARMv8.5 MTE tag store; almost certainly data inside `.text`, not executed code |

So: **on the instructions this game actually contains, the lifted C++ reproduces the A57 reference bit-exactly in
137,000 of 137,166 cases, and every one of the 166 exceptions is a limit of the reference model rather than a
disagreement.** Two of those families (FP16, RCpc) are instructions the game contains and the oracle cannot check;
covering them needs a newer Unicorn CPU model or another reference.

## Function level

The instruction corpus cannot see how instructions interact inside a function: a flag carried across a branch, a
shift whose amount came from an earlier result, a conditional select that depends on a compare three instructions
back. `func_diff.py` closes that for the simplest slice: **leaf functions that are straight-line, touch no guest
memory and no vector register**. For those the only inputs are x0..x30, SP and NZCV, and the only outputs are the
same, so both sides can start from one state and be compared exactly.

```
python tools/difftest/func_diff.py --n 20            # the pilot slice
python tools/difftest/func_diff.py --n 500 --seed 2  # the larger sample
```

It extracts the selected function bodies **verbatim from the lift output** (`c_*.cpp`), so what runs is the code that
ships rather than a re-lift, compiles them with `func_host.cpp` (which supplies the runtime symbols the lifted code
calls and runs each case under SEH), and drives Unicorn with the module image mapped at its guest base, the same
registers, PC = entry and LR = a sentinel the emulator stops at.

A case where **both** sides fault is reported as SKIP, not as a failure: an unmapped read is a host access violation
on one side and a `UcError` on the other, so "both faulted" is the only fair reading.

### Pool 1: no guest memory (`--pool pure`)

| sample | pool | identical | different | skipped |
|---|---|---|---|---|
| `--n 20` (seed 1) | 768 | **20** | 0 | 0 |
| `--n 500` (seed 2) | 768 | **500** | 0 | 0 |
| `--n 500 --allow-ctl` (seed 5) | 775 | **500** | 0 | 0 |

### Pool 2: guest memory (`--pool mem`)

These read and write through their registers, so the registers have to be address-shaped and both sides need the same
memory. `func_diff.py` maps, in both: the module image at its guest base **plus its 10.4 MiB `.bss`**, with RELATIVE
relocations applied the way the loader does; and a 512 KiB window whose contents are themselves address-shaped. Every
register points into that window, and the window's CRC after the call is compared too, so a store to the wrong address
shows up even when no register changes.

| sample | pool | identical | different | skipped |
|---|---|---|---|---|
| `--n 20` (seed 3) | 3,058 | **17** | 0 | 3 |
| `--n 500` (seed 3) | 3,058 | **460** | 0 | 40 |
| `--n 500` (seed 4) | 3,058 | **469** | 0 | 31 |
| `--n 500 --allow-ctl --allow-vec` (seed 5) | 4,744 | **455** | 0 | 45 |
| `--n 500 --allow-ctl --allow-vec` (seed 6) | 4,744 | **457** | 0 | 43 |

### Widening the pool: control flow and vectors

The two filters that keep the state small - no control flow, no vector registers - were also what kept the pool small.
Both can be dropped, and dropping them was worth more than any of the call-graph work:

| filters | pool |
|---|---|
| no vector, straight-line, memory allowed | 3,058 |
| no vector, control flow allowed | 4,069 |
| vector allowed too | **4,744** |

**Control flow** needs one guard: a function with a *backward* branch is a loop, the reference would stop at its
instruction budget but the host has no such thing and would hang, so `has_backward_jump()` keeps those out. Forward
branches, conditional branches and resolved jump tables all run on both sides. **Vector registers** are safe because
`Ctx` carries them and both sides compare all 128 bits of all 32 of them - the original exclusion was over-cautious.

The skips are cases where **both** sides faulted, at an address that is neither in the window nor in the image - a
value the function loaded and used as a pointer, which in the real game is set up at run time. 40/500 is the price of
not having a guest environment; it is reported, not hidden.
### Pool 3: functions that call other functions (`--closure`)

76% of the module's functions call another function, and a **stub cannot help them**: the lifted side would skip work the
reference still does, which is a guaranteed false difference. The callee has to be compiled in and run on both sides.

`--closure` extracts the caller **and its whole call tree** into the same translation unit, so `f_target(c)` resolves
and Unicorn executes the same guest code. The tree is bounded: depth 3, every member plain (no import, no indirect
call, no guest hook), and **no member with a backward branch** - the entry was already checked, but a *callee* with a
loop hangs the host, which has no instruction budget. That one is not hypothetical: it hung the first recursive run.

| sample | pool | identical | different | skipped |
|---|---|---|---|---|
| `--n 200 --closure --allow-ctl --allow-vec` (seed 7) | 2,034 | **152** | 0 | 48 |

The skip rate is higher than the leaf pools (24% against 9%): a function that calls out is likelier to chase a
pointer that the real game sets up at run time.
### Imports: the one place both sides can stop together

An import call cannot be run by either side - the lifted stub is `host_import(c, id)`, the guest stub is `adrp / ldr /
br x16` into the GOT. So it becomes a **synchronisation point**: the lifted side raises a private exception out of the
function and records the import id, and the reference side gets every GOT slot patched to a **per-import sentinel**
address (`img.jmprel()` gives the symbol index) and stops on it with a block hook. The registers at that instant are
compared, plus which import it was.

| sample | pool | identical | different | skipped | stopped at an import |
|---|---|---|---|---|---|
| `--n 200 --closure --allow-ctl --allow-vec` (seed 11) | 2,660 | **148** | 0 | 52 | 32 |
| `--n 200 --closure --allow-ctl --allow-vec` (seed 12) | 2,660 | **158** | 0 | 42 | 40 |

**x16 and x17 are not compared when the run stops at an import.** They are the PLT scratch registers (AAPCS IP0/IP1):
the real stub leaves the GOT address in x16 and the sentinel in x17, while the lifted stub is a single call that never
touches them. Comparing them would compare the two stubs, not the code under test.

### Four more bugs, all in the harness

Every difference this step produced was again its own bug. They are worth listing because each one looked like a
lifter defect from the outside:

1. **A cycle in the call graph killed the host process.** The closure walk *skipped* a target it had already seen
   instead of refusing it, so a recursive function was compiled and called itself until the stack died - and a stack
   overflow is not catchable by SEH, so the whole batch went with it. The walk now refuses a cycle, and the host is
   invoked in chunks so one bad case can no longer take the batch.
2. **The sentinel page was 4 KiB for 433 imports** (one slot every 16 bytes): an import past slot 256 pointed outside
   it and the reference faulted instead of stopping.
3. **The sentinel page was mapped on the reference side only.** A function that reads a GOT slot as *data* and
   dereferences it then faulted on the lifted side and read zeros on the reference - which is how it was found: the
   fault address was inside the sentinel range.
4. **The lifted stub never touches x16/x17** while the guest stub always does (see above).

### Where that leaves the coverage

| pool | functions |
|---|---|
| leaf, no guest memory | 775 |
| leaf, guest memory, control flow, vectors | 4,744 |
| callers, closure depth 3 | 2,034 |
| **total** | **7,553 of 48,972 = 15.4%** |

### Three "differences" that were the harness, not the lifter

Every non-zero diff this harness produced was its own bug, and each had a different cause. They are listed because the
next person will meet the same three:

1. **Asymmetric persistence.** The host ran all cases in one process, so a `.bss` store from case 1 survived into case
   2, while the reference side built a fresh machine per case. One side read a value only it had ever written. Fixed by
   restoring the image and the window before every case on the host.
2. **The wrong CPU model.** `Uc(...)` without `cpu=UC_CPU_ARM64_MAX` has no ARMv8.1 LSE atomics, so the reference
   faulted on a `ldadd` the lifted side ran fine. The oracle's own harness passes `MAX` and sets `CPACR_EL1`; this one
   now does too.
3. **Misaligned addresses.** AArch64 requires natural alignment for exclusive accesses, and Unicorn faults on a
   misaligned `ldaxr` where the host's `__atomic_*` does not. Aligning the address band to 8 bytes removed the fake
   difference *and* lowered the skip rate (50 -> 40 at seed 3).

The other big one was a real gap rather than a bug in the comparison: **the `.bss` was not mapped at all** (10.4 MiB
of module globals), so every function that touched one faulted just past the end of the image and read as a skip.
Mapping it took the 20-case sample from 10 identical to 17.

## What this does not do

Neither pool covers functions that call other functions (37,452 of 48,972), functions with control flow, vector
registers, TLS, or anything that reaches an SVC or an import. FPCR/FPSR are not modelled (`docs/GAPS.md`), so FPSR is
not compared. The two pools together are 3,058 + 768 functions, and the samples above say nothing about the other
~45,000 - in particular nothing about any function that calls another one, which is 76% of the module.
