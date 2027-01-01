"""Compare capture grids for the two outputs of the TLOU2 720p resolve.

Usage: python resolve_replay.py /path/to/gpu-capture
The model truncates FP16 mantissas as observed in the healthy R33 captures.
A Vulkan blit may round differently. No device data is bundled.
"""
import re
import sys
from pathlib import Path
import numpy as np

base = Path(sys.argv[1])
records = {}
for line in (base / "passes.txt").open():
    match = re.search(r"grid (\d+\.raw) (tlou-resolve|tlou-packed-before) .*?1280x720 format=(\w+).*?flip=(\d+) event=(\d+) shader=62739333b205bedf", line)
    if match:
        file, label, fmt, flip, event = match.groups()
        key = "before" if label.endswith("before") else fmt
        records.setdefault((flip, event), {})[key] = base / file

pairs = 0
for index, files in records.items():
    if not {"R16G16B16A16Sfloat", "B10G11R11UfloatPack32"} <= files.keys():
        continue
    h = np.fromfile(files["R16G16B16A16Sfloat"], "<f2").reshape(-1, 4)[:, :3].copy()
    if not np.isfinite(h).all() or (h < 0).any():
        raise ValueError(f"Unexpected history values at {index}")
    bits = h.view("<u2").astype("<u4")
    model = (bits[:, 0] >> 4) | ((bits[:, 1] >> 4) << 11) | ((bits[:, 2] >> 5) << 22)
    for name in ("before", "B10G11R11UfloatPack32"):
        if name not in files:
            continue
        packed = np.fromfile(files[name], "<u4")
        assert packed.shape == model.shape
        invalid = np.logical_or.reduce([((packed >> shift) & 31) == 31 for shift in (6, 17, 27)])
        print(index, name, "samples", len(model), "exact", (model == packed).sum(), "invalid", invalid.sum())
    pairs += 1
if not pairs:
    raise ValueError("No paired resolve grids")
