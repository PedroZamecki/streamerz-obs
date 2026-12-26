"""Save sparse 16 by 16 tile differences from the synthetic libobs gallery."""
from pathlib import Path
import sys

folder = Path(sys.argv[1])
original = (folder / 'base.rgba').read_bytes()
if len(original) != 1280 * 720 * 4:
    raise ValueError('Expected a 720p gallery')
for path in sorted(folder.glob('*.rgba')):
    if path.stem == 'base':
        continue
    pixels = path.read_bytes()
    totals = [0] * (80 * 45)
    for i, (a, b) in enumerate(zip(original, pixels, strict=True)):
        if a != b and i % 4 != 3:
            tile = i // (1280 * 64) * 80 + i // 64 % 80
            totals[tile] += abs(a - b)
    print('{"' + path.stem + '", {')
    row = ''
    for i, total in enumerate(totals):
        if total:
            row += f'{{{i},{total}}},'
            if len(row) > 100:
                print(row)
                row = ''
    print(row + '}},')
