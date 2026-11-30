# The recompiler patches

`third_party/nxrecomp` is a **git-ignored checkout** of the upstream recompiler at the commit this build needs
(`e7a5a54`; see [docs/BUILD.md](../../docs/BUILD.md) section 2 - do not `git clone` it, the upstream rewrote its
history and the commit is no longer fetchable). This project changes that tree, and until these files existed those
changes lived only in the checkout and reached other machines by **repacking the release tarball**: not reviewable,
not diffable, not reproducible.

They are patch files now.

```powershell
pwsh -File tools/lifter/apply-patches.ps1          # apply what is missing (idempotent)
pwsh -File tools/lifter/apply-patches.ps1 -Check   # report only; exit 1 if something is missing
```

| patch | what |
|---|---|
| `0001-retail-301-instructions` | the retail 3.0.1 program uses instruction families the dev build does not: ARMv8.3 pointer authentication and MTE (as no-ops, pointers stay plain pointers), the ARMv8.1 `LDAPR` acquire loads (2,559 in main, 2,734 in sdk), and half-precision SIMD lanes. Also wraps two CFI values to the widths of `NxCfiRow`, which the parser hands over out of range and which failed to compile. |
| `0002-xc2ns2-game-profile` | `recomp/games/xc2ns2/`: the module table, bases and per-game settings the lifter needs for this title. |

## What is NOT a patch

The recompiler's build also needs two files a bare checkout does not have: `recomp/scripts/nx_env.cmd` (its build
steps run `cmd /c scripts/nx_env.cmd <cmd...>`) and a `clang-cl.cmake` that finds LLVM where it is installed. Those
are **machine setup, not project changes** - they name local tool paths, which this repository does not carry (see the
personal-path invariant, and `AGENTS.md`). `tools/difftest/run-difftest.ps1` generates both; nothing else needs them.

## Adding one

Change the checkout, then `git -C third_party/nxrecomp diff -- <paths> > tools/lifter/patches/000N-<name>.patch`
(for new files, `git add -N` them first so the diff carries them, then `git reset` to leave the index alone).
The next one is register localization.

## What these patches have to do with the differential oracle

The instruction-level oracle ([tools/difftest](../difftest/README.md)) reports exactly 166 cases it cannot check,
in three families: `fneg v.8h` (FP16), `ldapr`/`ldaprb` (ARMv8.1 RCpc) and `stg` (MTE). **Those are the same three
families `0001` adds.** The reference is a Cortex-A57 model, which does not have them; the console does, and the
lifter had to learn them. So the 166 are a limit of the reference, not a defect in the lifted code - and the two
findings corroborate each other from opposite ends.
