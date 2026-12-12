#!/usr/bin/env python3
"""Compare the first/last MC dumps of three cold boots, excluding the RAM probes."""

import argparse
import csv
import re
from pathlib import Path


def registers(path, words):
    groups = []
    for key, value in re.findall(
        rb"(?mi)^([0-9a-f]{8}): +([0-9a-f]{16})\b", path.read_bytes()
    ):
        offset = int(key, 16)
        if offset == 0:
            if len(groups) == 7:
                break  # PMON's next dump is an eight-word RAM test, not MC registers.
            groups.append({})
        if not groups or offset != 8 * len(groups[-1]):
            raise ValueError(f"{path}: unexpected word at 0x{offset:03x}")
        groups[-1][offset] = "0x" + value.decode().lower()
    if len(groups) != 7 or any(len(g) != words for g in groups):
        raise ValueError(f"{path}: expected 7 x {words} MC registers")
    return groups


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("pmon", type=Path)
    parser.add_argument("previous", type=Path)
    parser.add_argument("current", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    traces = {
        "pmon": registers(args.pmon, 110),
        "previous": registers(args.previous, 100),
        "current": registers(args.current, 110),
    }
    with args.output.open("x", encoding="utf-8", newline="") as stream:
        writer = csv.writer(stream)
        stages = {"initial": 0, "final": -1}
        writer.writerow(
            ["offset"] + [f"{name}_{stage}" for stage in stages for name in traces]
        )
        for offset in traces["pmon"][0]:
            writer.writerow(
                [f"0x{offset:03x}"]
                + [
                    trace[t].get(offset, "")
                    for t in stages.values()
                    for trace in traces.values()
                ]
            )
    for name in ("previous", "current"):
        for stage, t in stages.items():
            ref = traces["pmon"][t]
            observed = traces[name][t]
            differences = [k for k in observed if observed[k] != ref[k]]
            print(
                f"{name} {stage}: {len(differences)}/{len(observed)} differ from PMON, "
                f"{len(ref) - len(observed)} absent"
            )
            print(" ".join(f"0x{k:03x}" for k in differences))


if __name__ == "__main__":
    main()
