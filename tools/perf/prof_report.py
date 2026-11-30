#!/usr/bin/env python3
# Turn the runtime sampler's folded stacks into the table that answers one question:
# of the time the game spends per frame, how much is lifted game logic and how much is NVN replay / memory mirroring?
#
#   python tools/perf/prof_report.py <folded> [--thread main] [--top 25]
#
# Folded format (runtime/src/diag/sampler.cpp): <label>;<thread>;<outer>;...;<leaf> <count>
import sys, collections, argparse

GAME = lambda f: f.startswith("f_") and all(c in "0123456789abcdef" for c in f[2:])

def bucket(leaf):
    f = leaf.lower()
    if leaf == "[wait]":            return "kernel wait"
    if GAME(leaf):                  return "lifted game logic"
    if "mirror" in f:               return "memory mirror"
    if "nvn" in f or "cmdmem" in f or "gfx" in f or "vk_" in f or "replay" in f:
        return "NVN replay / GPU"
    if "svc" in f or "ipc" in f or "kernel" in f: return "kernel / IPC"
    return "other runtime"

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("folded")
    ap.add_argument("--thread", default="")
    ap.add_argument("--top", type=int, default=25)
    a = ap.parse_args()
    per_thread = collections.Counter()
    leaf_by_thread = collections.defaultdict(collections.Counter)
    bucket_by_thread = collections.defaultdict(collections.Counter)
    stacks = collections.Counter()
    for line in open(a.folded, encoding="utf-8", errors="replace"):
        line = line.rstrip("\n")
        if not line:
            continue
        head, _, cnt = line.rpartition(" ")
        try:
            n = int(cnt)
        except ValueError:
            continue
        frames = head.split(";")
        if len(frames) < 2:
            continue
        label, thread = frames[0], frames[1]
        stack = frames[2:]
        if not stack:
            continue
        per_thread[thread] += n
        leaf = stack[-1]
        leaf_by_thread[thread][leaf] += n
        bucket_by_thread[thread][bucket(leaf)] += n
        stacks[(thread, tuple(stack))] += n
    total = sum(per_thread.values())
    if not total:
        print("no samples"); return
    print("samples: %d" % total)
    print()
    print("=== per thread ===")
    for t, n in per_thread.most_common():
        print("  %-16s %8d  %5.1f%%" % (t, n, 100.0 * n / total))
    threads = [a.thread] if a.thread else [t for t, _ in per_thread.most_common()]
    for t in threads:
        n = per_thread[t]
        if not n:
            continue
        print()
        print("=== thread %s: where the leaf is (%% of this thread) ===" % t)
        for b, m in bucket_by_thread[t].most_common():
            print("  %-22s %8d  %5.1f%%" % (b, m, 100.0 * m / n))
        print()
        print("  top %d leaf functions:" % a.top)
        for f, m in leaf_by_thread[t].most_common(a.top):
            print("    %-40s %7d  %5.1f%%" % (f[:40], m, 100.0 * m / n))
    print()
    print("=== heaviest stacks ===")
    for (t, st), n in stacks.most_common(10):
        chain = " <- ".join(reversed(st[-4:]))
        print("  %6d  %-12s %s" % (n, t, chain[:150]))

if __name__ == "__main__":
    main()