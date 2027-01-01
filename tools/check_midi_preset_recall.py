#!/usr/bin/env python3
"""Check actual host simulator Program Change path and unchanged bank bytes."""
import re
from pathlib import Path

log = Path("build/host/out/midi-preset-recall.log").read_text().splitlines()
snap, marker = {}, None
for line in log:
    if line.startswith(("STATE ", "LIB ")) and marker:
        snap[marker] = dict(re.findall(r"([a-z_][a-z_0-9]*)=([A-Za-z0-9]+)", line))
        marker = None
    elif line.split() and line.split()[0].isupper():
        marker = line.split()[0]

def current(label, slot):
    assert int(snap[label]["current"]) == slot - 1, (label, snap[label])

assert snap["CHANNEL"]["midich"] == "16"
assert snap["WRONG_CHANNEL"]["current"] == snap["BEFORE"]["current"]
current("SLOT4", 4)
assert snap["SLOT4_SOUND"]["hash"] == snap["SLOT4_SOUND"]["bank"]
assert snap["MUTATING"]["run"] == "1"
for label in ("EMPTY", "INVALID"):
    current(label, 4)
    assert snap[label + "_SOUND"]["run"] == "1"
    assert snap[label + "_SOUND"]["engine"] == "27"
current("RECALL4", 4)
assert snap["RECALL4_SOUND"]["hash"] == snap["SLOT4_SOUND"]["hash"]
assert snap["RECALL4_SOUND"]["run"] == "0"
current("SLOT16", 16)
assert snap["SLOT16_SOUND"]["hash"] == snap["SLOT16_SOUND"]["bank"]
for label in ("WRONG_CHANNEL", "SLOT4", "EMPTY", "INVALID", "RECALL4", "SLOT16"):
    assert snap[label]["flashhash"] == snap["BEFORE"]["flashhash"], label
    assert snap[label]["used"] == snap["BEFORE"]["used"], label
current("SAVED32", 32)
current("RECALL32", 32)
assert snap["RECALL32_SOUND"]["engine"] == "28"
assert snap["RECALL32_SOUND"]["hash"] == snap["RECALL32_SOUND"]["bank"]
assert snap["RECALL32"]["flashhash"] == snap["SAVED32"]["flashhash"]
print("PROGRAM CHANGE PASS: channel filtering, exact first/last bank addresses, empty/out of range ignored, recall stops mutation, flash unchanged")
