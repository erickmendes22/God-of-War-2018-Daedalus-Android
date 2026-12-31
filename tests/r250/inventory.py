"""Count VS programs with different SPIR-V binding starts in a flat pipeline directory."""
import collections, struct, sys
from pathlib import Path

root = Path(sys.argv[1])
groups = collections.defaultdict(list)
modules = {}
for file in root.glob('*.spv'):
    name, idx = file.stem.split('_')
    seed = int(name, 16)
    words = memoryview(file.read_bytes()).cast('I')
    assert words[0] == 0x07230203
    stage, bindings, i = None, set(), 5
    while i < len(words):
        size, opcode = divmod(words[i], 65536)
        assert size and i + size <= len(words)
        if opcode == 15:
            stage = words[i+1]
        if opcode == 71 and words[i+2] == 33:
            bindings.add(words[i+3])
        i += size
    if stage == 0:
        mid = seed ^ (int(idx) + 0x9e3779b9 + (seed << 12) + (seed >> 4))
        groups[seed].append(min(bindings, default=None))
        modules[mid] = seed
eligible = {k for k, v in groups.items() if len(v) <= 8 and len(set(v) - {None}) >= 2}
total = possible = 0
for file in root.glob('g_*.key'):
    ids = struct.unpack_from('<5Q', file.read_bytes(), 8)
    total += 1
    possible += any(modules.get(x) in eligible for x in ids)
print('VS programs, multi-start candidates, graphics keys, potential keys:',
      len(groups), len(eligible), total, possible)
