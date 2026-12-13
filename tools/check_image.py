"""Offline verification using the same Intel HEX reader as stcgal 1.10."""
from hashlib import sha256
from pathlib import Path
import sys

import stcgal
from stcgal.ihex import IHex
from stcgal.models import MCUModelDatabase

base = Path(sys.argv[1])
model = MCUModelDatabase.find_model(0xF764)
if model.name != "STC8G2K64S4" or stcgal.__version__ != "1.10":
    raise SystemExit("Expected STC8G2K64S4 in stcgal 1.10")
raw = base.with_suffix(".bin").read_bytes()
if len(raw) < 3 or raw[0] != 0x02 or int.from_bytes(raw[1:3], "big") >= len(raw):
    raise SystemExit("Missing SDCC LJMP reset vector or target out of image")
padded = (len(raw) + 511) // 512 * 512
if padded > model.code:
    raise SystemExit("Padded image exceeds stcgal model code limit")
for ext in (".hex", ".ihx"):
    file = base.with_suffix(ext)
    if not file.read_bytes().rstrip().endswith(b":00000001FF"):
        raise SystemExit(f"Missing EOF in {file}")
    if IHex.read_file(file).extract_data() != raw:
        raise SystemExit(f"{file} differs from binary")
print(f"OK offline stcgal {stcgal.__version__}, {model.name} {model.magic:04X}, "
      f"{len(raw)} bytes, padded {padded}/{model.code}, BIN SHA256 {sha256(raw).hexdigest()}")
