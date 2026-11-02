"""Current-segment sprite sources must agree exactly with the original's consumed colour payload."""
from pathlib import Path
import re
import sys
from PIL import Image, ImageChops
root = Path(sys.argv[1])
def rows(mode):
    return [line.split() for line in (root / mode / 'hashes.txt').read_text().splitlines() if not line.startswith('#')]
baseline = rows('off')
assert len(baseline) == 6400
for mode in ('off', 'shadow', 'supported'):
    current = rows(mode)
    assert len(current) == len(baseline)
    assert all(a[:2] == b[:2] for a, b in zip(baseline, current)), f'{mode}: RAM/clock changed'
    assert all(a[2] == b[2] for a, b in zip(baseline, current)), f'{mode}: composited pixels changed'
    log = (root / mode / 'run.log').read_text()
    assert 'MISMATCH' not in log and 'fatal:' not in log
    audits = re.findall(r'sprites AUDIT .*?engine=(\d).*?fragments=(\d+).*?pixels=(\d+) different=(\d+)', log)
    if mode != 'off':
        assert audits and all(int(a[3]) == 0 for a in audits), f'{mode}: sprite atlas differs'
        assert max(int(a[1]) for a in audits) > 1, 'multi-fragment coverage missing'
        assert sum(int(a[2]) for a in audits) > 10000
    assert ('sprites SUBSTITUTE' in log) == (mode == 'supported')
    if mode == 'supported':
        assert re.search(r'sprites INDEPENDENT .*visible=1', log), 'independent sprite pass was not used'
    with Image.open(root / 'off/game.png') as a, Image.open(root / mode / 'game.png') as b:
        assert ImageChops.difference(a.convert('RGB'), b.convert('RGB')).getbbox() is None
print('PASS: 6400 identical RAM/clock/picture hashes and PNGs in off/shadow/supported; multi-fragment atlas audits exact')
