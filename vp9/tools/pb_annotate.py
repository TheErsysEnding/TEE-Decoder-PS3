#!/usr/bin/env python3
"""Branch probabilities for the SPU build of a C source, taken from a clang coverage export.

The SPU has no branch prediction: a taken branch the compiler did not expect costs 18 cycles. GCC guesses the
directions from the code's shape; this script tells it what a real run measured. Every condition of the source that
the coverage export (llvm-cov export -format=text, source-based coverage of a native build of the same source) has
counts for is wrapped in VP9_PB(condition, probability-of-true). The source defines VP9_PB as
__builtin_expect_with_probability for the SPU and as the plain condition elsewhere, so the wrapped source computes
exactly what the original does.

usage: pb_annotate.py source.c export.json out.c [min_count]
"""
import json
import sys


def main():
    src_path, json_path, out_path = sys.argv[1:4]
    min_count = int(sys.argv[4]) if len(sys.argv) > 4 else 20000
    lines = open(src_path, encoding="utf-8").read().split("\n")
    data = json.load(open(json_path))["data"][0]
    recs = None
    for f in data["files"]:
        if f["filename"].endswith(src_path.split("/")[-1]):
            recs = f["branches"]
    if recs is None:
        raise SystemExit("no coverage for " + src_path)
    spans = {}
    for ls, cs, le, ce, t, fcount, fid, efid, kind in recs:
        if (ls, cs) == (le, ce) or fid != efid:      # a switch case; a macro expansion
            continue
        key = (ls, cs, le, ce)
        a = spans.setdefault(key, [0, 0])
        a[0] += t
        a[1] += fcount
    edits = []                                       # (line, col, text), 0-based
    done = skipped = 0
    report = []
    for (ls, cs, le, ce), (t, fcount) in spans.items():
        n = t + fcount
        if n < min_count:
            skipped += 1
            continue
        if ls == le and ce - 1 < len(lines[ls - 1]) and lines[ls - 1][ce - 1] == "(":
            # the condition ends in a macro call: clang's region stops at the macro's name; take its arguments in
            depth, k = 0, ce - 1
            while k < len(lines[ls - 1]):
                depth += {"(": 1, ")": -1}.get(lines[ls - 1][k], 0)
                k += 1
                if depth == 0:
                    break
            if depth:
                skipped += 1
                continue
            ce = k + 1
        text = lines[ls - 1][cs - 1:] if ls != le else lines[ls - 1][cs - 1:ce - 1]
        if text.lstrip().startswith(("case ", "default")):
            skipped += 1                             # a switch label
            continue
        if ls == le and text.count("(") != text.count(")"):
            skipped += 1                             # not a whole expression
            continue
        # a condition that is part of a preprocessor line or already annotated stays as it is
        if lines[ls - 1].lstrip().startswith("#") or "VP9_PB(" in text or "__builtin_expect" in lines[ls - 1]:
            skipped += 1
            continue
        p = min(max(t / n, 0.0005), 0.9995)
        rest = (lines[le - 1][ce - 1:] + " " + (lines[le] if le < len(lines) else "")).lstrip()
        # the bool decoder's own selections stay selections; other ?: conditions only when they are nearly constant
        # (a branch the compiler lays out well beats a select there, and nowhere else)
        if text.strip() == "bit" or (rest.startswith("?") and 0.03 < p < 0.97):
            skipped += 1
            continue
        edits.append((le - 1, ce - 1, ", %.4f)" % p))
        edits.append((ls - 1, cs - 1, "VP9_PB("))
        report.append((n, p, ls, text.strip()[:70]))
        done += 1
    # nested spans cannot occur (clang reports the leaves of && / ||); apply from the back
    for li, col, text in sorted(edits, key=lambda e: (e[0], e[1], e[2].startswith("VP9_PB(")), reverse=True):
        lines[li] = lines[li][:col] + text + lines[li][col:]
    open(out_path, "w", encoding="utf-8").write("\n".join(lines))
    print("%d conditions annotated, %d left alone (rare, macro, preprocessor or annotated by hand)" % (done, skipped))
    for n, p, ls, text in sorted(report, reverse=True)[:60]:
        print("  %9.1f M  p(true) %.3f  line %4d  %s" % (n / 1e6, p, ls, text))


if __name__ == "__main__":
    main()
