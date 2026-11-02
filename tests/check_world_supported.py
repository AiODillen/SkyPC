"""Exact replay gate for source-layer substitution; artifacts contain only local user-ROM output."""
from pathlib import Path
import sys
from PIL import Image, ImageChops
root = Path(sys.argv[1])
def rows(mode):
    return [s.split() for s in (root / mode / 'hashes.txt').read_text().splitlines() if not s.startswith('#')]
a, b = rows('original'), rows('supported')
assert len(a) == len(b) == 6400
assert all(x[:2] == y[:2] for x, y in zip(a, b)), 'RAM/clock changed'
assert all(x[2] == y[2] for x, y in zip(a, b)), 'composited pixels changed'
for mode in ('original', 'supported'):
    log = (root / mode / 'run.log').read_text()
    assert 'MISMATCH' not in log and 'fatal:' not in log
log = (root / 'supported/run.log').read_text()
assert 'world provider 0/3 SUBSTITUTE' in log and 'world provider 1/3 SUBSTITUTE' in log
assert 'FALLBACK' in log, 'fallback was not exercised'
with Image.open(root / 'original/game.png') as x, Image.open(root / 'supported/game.png') as y:
    assert ImageChops.difference(x.convert('RGB'), y.convert('RGB')).getbbox() is None
print('PASS: 6400 identical RAM/clock and composited-picture hashes; PNG identical; both engines substituted with fallback')
