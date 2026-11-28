import argparse
import re
import sys
from pathlib import Path

parser = argparse.ArgumentParser(description="Write a determinism reference file from the log of a checked run.")
parser.add_argument("log", type=Path, help="game.log of a run made with the determinism check settings")
parser.add_argument("output", type=Path, help="reference file to write, named ref-<disc id>.txt")
arguments = parser.parse_args()

disc = None
fingerprint = None
every = None
checkpoints = []
ended = None
for line in arguments.log.read_text(encoding="utf-8", errors="replace").splitlines():
    found = re.search(r"online profile: .* disc ([0-9a-f]{16});", line)
    if found:
        disc = found.group(1)
    found = re.search(r"\sboot\s+build (.*)$", line)
    if found and fingerprint is None:
        fingerprint = found.group(1).strip()
    found = re.search(r"determinism\s+retrace (\d+) virtual -?\d+ ns total ([0-9a-f]{16})", line)
    if found:
        checkpoints.append((int(found.group(1)), found.group(2)))
    found = re.search(r"replay: the record ends after frame (\d+)", line)
    if found:
        ended = int(found.group(1))

if disc is None or not checkpoints or ended is None:
    sys.exit("the log is not a complete checked run (profile line, checkpoints or the end of the record is missing)")
every = checkpoints[1][0] - checkpoints[0][0] if len(checkpoints) > 1 else checkpoints[0][0]
lines = ["wpdet 1", "disc " + disc, "every %d" % every, "frames %d" % ended, "engine " + (fingerprint or "unknown")]
lines += ["%d %s" % checkpoint for checkpoint in checkpoints]
arguments.output.parent.mkdir(parents=True, exist_ok=True)
arguments.output.write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")
print("%d checkpoints, every %d retraces, %d frames, disc %s" % (len(checkpoints), every, ended, disc))
