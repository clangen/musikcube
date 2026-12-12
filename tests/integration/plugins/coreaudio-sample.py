"""Capture the stalled process and identify the player's wait call from its return address."""

from pathlib import Path
import re
import subprocess
import sys

pid, report, player_source, binary = sys.argv[1:]
subprocess.run(["/usr/bin/sample", pid, "1", "10", "-file", report], check=True)
sample = Path(report).read_text()
source = Path(player_source).read_text().splitlines()
frames = re.findall(r"Player::(?:WriteTrack|WaitForBuffers)\([^\n]*?\[(0x[\da-fA-F]+)\]", sample)
if not frames:
    print("CoreAudio sample: no playback buffer wait frame found", flush=True)

load = re.search(r"^Load Address:\s*(0x[0-9a-fA-F]+)", sample, re.MULTILINE)
if not load:
    sys.exit("CoreAudio sample: executable load address unavailable")

for address in dict.fromkeys(frames):
    # A suspended caller's return address points just past its call instruction.
    result = subprocess.run(["/usr/bin/atos", "-o", binary, "-l", load[1], "-i", hex(int(address, 16) - 1)],
                            capture_output=True, text=True)
    location = result.stdout.strip() or result.stderr.strip()
    print(f"CoreAudio player frame {address}: {location}", flush=True)
    for line in re.findall(r"Player\.cpp:(\d+)", location):
        index = int(line) - 1
        if 0 <= index < len(source):
            print(f"  Player.cpp:{line}: {source[index].strip()}", flush=True)
