#!/usr/bin/env python3
"""Compares the FT8/FT4 message packer with WSJT-X's own ft8code and ft4code. See README.md.

  compare.py --driver build/ft8_encode --wsjtx <folder with ft8code and ft4code> [--golden tests/data/ft8_encoder_golden.tsv]

Exit 1 when any message packs differently. --golden writes the test's sample from WSJT-X's answers.
"""
import argparse
import concurrent.futures
import os
import re
import subprocess
import sys
import tempfile

import messages

COLUMNS = ["type", "subtype", "type name", "received text", "bits", "FT8 tones", "FT4 tones"]


def after(lines, start, skip):
    i = next(i for i, l in enumerate(lines) if l.startswith(start))
    return lines[i + skip].replace(" ", "")


def wsjtx(tools, message, work):
    """WSJT-X's answer in the driver's columns; None when a tool fails, which it does by reading past its input."""
    answers = []
    for tool in ("ft8code", "ft4code"):
        p = subprocess.run([os.path.join(tools, tool), message], cwd=work, capture_output=True, text=True, timeout=20)
        if p.returncode:
            return None
        answers.append(p.stdout.split("\n"))
    ft8, ft4 = answers
    row = ft8[next(i for i, l in enumerate(ft8) if l.startswith("-----")) + 1]
    m = re.match(r"\s*\*?\s*(\d+)\.(\d*)\s+(.*)$", row[79:])
    tones4 = after(ft4, "Channel symbols", 2)[1:-1]   # without the two ramp symbols
    return [m[1], m[2], m[3].strip(), row[42:79].rstrip(), after(ft8, "Source-encoded message, 77 bits", 1),
            after(ft8, "Channel symbols", 2), tones4]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--driver", required=True)
    ap.add_argument("--wsjtx", required=True)
    ap.add_argument("--golden", help="write a sample of up to 60 messages of each type")
    args = ap.parse_args()

    todo = messages.messages()
    p = subprocess.run([args.driver], input="\n".join(todo) + "\n", capture_output=True, text=True, check=True)
    ours = [l.split("\t") for l in p.stdout.splitlines()]
    with tempfile.TemporaryDirectory() as work, concurrent.futures.ThreadPoolExecutor(4) as pool:
        theirs = list(pool.map(lambda m: wsjtx(args.wsjtx, m, work), todo))

    different, undefined, sample = [], 0, {}
    for message, mine, other in zip(todo, ours, theirs):
        if mine == ["undefined"]:
            undefined += 1
            continue
        if other and other[3] == "*** bad message ***":
            other[6] = mine[6]   # nothing is sent; ft4code prints what was left in memory
        if mine != other:
            names = [c for c, a, b in zip(COLUMNS, mine, other or []) if a != b] or ["WSJT-X failed"]
            different.append("%s: %s" % (message, ", ".join(names)))
        else:
            sample.setdefault(other[2] if other[3][0:3] != "***" else "bad", []).append("\t".join([message] + other))
    print("%d messages, %d packed differently, %d left out because WSJT-X's answer isn't defined"
          % (len(todo), len(different), undefined))
    for text in different[:40]:
        print("  " + text)
    if args.golden and not different:
        with open(args.golden, "w") as f:
            f.write("# Messages packed by WSJT-X 3.0.2's ft8code and ft4code; written by tools/ft8-encoder/compare.py.\n")
            f.write("# message, " + ", ".join(COLUMNS) + "\n")
            for name in sorted(sample):
                rows = sample[name]
                step = max(1, len(rows) // 60)
                f.writelines(r + "\n" for r in rows[::step][:60])
    return 1 if different else 0


if __name__ == "__main__":
    sys.exit(main())
