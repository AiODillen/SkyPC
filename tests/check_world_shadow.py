"""Verify W0 original/shadow replay and layer evidence. No game data is embedded here."""
import json
from pathlib import Path
import statistics
import sys
from PIL import Image, ImageChops

root = Path(sys.argv[1])
def hashes(name):
    return [line.split() for line in (root / name / 'hashes.txt').read_text().splitlines() if not line.startswith('#')]
a, b = hashes('original'), hashes('shadow')
assert len(a) == len(b) == 6400
assert all(x[:2] == y[:2] for x, y in zip(a, b)), 'guest RAM/clock changed'
assert all(x[2] == y[2] for x, y in zip(a, b)), 'visible picture hash changed'
with Image.open(root / 'original/game.png') as x, Image.open(root / 'shadow/game.png') as y:
    assert ImageChops.difference(x.convert('RGB'), y.convert('RGB')).getbbox() is None
rows = [json.loads(s) for s in (root / 'shadow/layers/comparison.jsonl').read_text().splitlines()]
assert len(rows) >= 8 and all(r['match'] and r['guest_unchanged'] for r in rows)
assert all(r['atlas_pixels'] == 131072 and r['max_delta'] == 0 for r in rows)
assert len({(r['scroll_x'], r['scroll_y']) for r in rows}) >= 3, 'scroll was not exercised'
assert len({r['epoch'] for r in rows}) >= 2, 'off/shadow cache invalidation was not exercised'
assert any(r['upload_bytes'] == 0 for r in rows), 'no cache hit'
for name in ('original', 'shadow'):
    assert 'MISMATCH' not in (root / name / 'run.log').read_text()
print(f"PASS: {len(a)} identical RAM/clock and picture hashes; PNG identical; {len(rows)} exact layer/viewport matches")
for name in ('capture_cpu_ms', 'upload_cpu_ms', 'upload_gpu_ms', 'draw_cpu_ms', 'draw_gpu_ms', 'readback_cpu_ms', 'verification_cpu_ms'):
    print(f'{name}: median {statistics.median(r[name] for r in rows[1:]):.6f}')
print('payload bytes:', {k: max(r[k] for r in rows) for k in ('gpu_payload_bytes', 'snapshot_bytes', 'audit_cpu_payload_peak_bytes')})
