"""Writes the page's numbers from the files themselves, so nobody types them.

    python3 facts.py ../game/src/table.rt PROGRAM COUNTS BREAK SAMPLE > facts.js

COUNTS is what test/every_position printed, and BREAK what break.cpp printed.
SAMPLE has the runs that the emulator was compared on.
"""
import hashlib
import json
import re
import sys

table, program, counts, change, sample = (open(path, "rb").read() for path in sys.argv[1:])
counts, table = counts.decode(), table.decode()
old, new, line = change.decode().split()
entries = [int(n) for body in re.findall(r"\] = \[([^\]]*)\]", table) for n in re.findall(r"\d+", body)]


def count(pattern):
    return int(re.search(pattern, counts)[1])


assert all(entry.to_bytes(8, "little") in program for entry in entries[::1000])
assert int(old) in entries and program.count(int(old).to_bytes(8, "little")) == 1
facts = {
    "table": len(entries),
    "positions": count(r"(\d+) positions, \d+ runs of the program"),
    "runs": count(r"(\d+) runs of the program"),
    "games": count(r"(\d+) different games"),
    "longest": count(r"more than (\d+) of your moves"),
    "compared": sample.count(b"\n"),
    "sha256": hashlib.sha256(program).hexdigest(),
}
print("// Written by solver/facts.py.")
print(f"export const FACTS = {json.dumps(facts)};")
print("// The change that the page's button makes, and how to win after it.")
print(f'export const DAMAGE = {{ from: "{old}", to: "{new}", line: "{line}" }};')
