"""Convert a Keychron Launcher layout export from the original B1 Pro US
(PID 0x0711) to the 2025 revision (PID 0x071a, "25k", shield keychron_b1_usn).

Exports store bindings by matrix row/column, and the two revisions are wired
differently, so an unconverted import lands on the wrong keys. This maps
old row/col -> physical key -> new row/col using both firmware matrix
transforms, sets the new keyboard id and recomputes the MD5 the Launcher
checks (md5 of the compact JSON of "keymap").

usage: python3 tools/convert_layout_b1_to_b1n.py old_export.json new_export.json
(run from anywhere; set ZMK below if the repo is not at /home/claude/zmk)
"""
import os
import json, re, hashlib, sys
ZMK = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'app')
def transform(path):
    src = open(path).read()
    src = re.sub(r'//[^\n]*', '', src)                      # drop comments (incl. the old commented-out map)
    body = src[src.index('map = <'):]
    body = body[:body.index('>;')]
    return [(int(r), int(c)) for r, c in re.findall(r'RC\((\d+),\s*(\d+)\)', body)]
old_t = transform(f'{ZMK}/boards/shields/keychron/b1/us/keychron_b1_us.overlay')
new_t = transform(f'{ZMK}/boards/shields/keychron/b1n/us/keychron_b1_usn.overlay')
assert len(old_t) == len(new_t) == 82, (len(old_t), len(new_t))
assert len(set(old_t)) == len(old_t) and len(set(new_t)) == len(new_t)

# cross-check the new transform against Keychron's Launcher definition (physical order by y, x)
vdef = json.load(open(f'{ZMK}/src/launcher/b1pro_us_25k_v1.00_20250822.json'))
keys = sorted(vdef['layouts']['keys'], key=lambda k: (int(k['y'] + 0.01), k['x'], k['y']))  # half-height up/down arrows share a slot
vrc = [(k['row'], k['col']) for k in keys]
print('launcher keys:', len(vrc), '| firmware keys (w/o mode switch):', len(new_t) - 5)
print('launcher order == firmware order:', vrc == new_t[:77])

old_to_new = {o: n for o, n in zip(old_t, new_t)}
old = json.load(open(sys.argv[1]))
out_layers = []
for L in old['keymap']:
    vals = {(k['row'], k['col']): k['val'] for k in L}
    lost = [(rc, v) for rc, v in vals.items() if v not in (0,) and rc not in old_to_new]
    if lost: print('WARNING unmapped non-empty cells:', lost)
    newvals = {}
    for o, n in old_to_new.items():
        newvals[n] = vals.get(o, 0)
    out_layers.append([{'col': k['col'], 'row': k['row'], 'val': newvals.get((k['row'], k['col']), 0)} for k in L])
km_json = json.dumps(out_layers, separators=(',', ':'))
res = {'id': vdef['vendorProductId'], 'keymap': out_layers, 'version': old['version'],
       'MD5': hashlib.md5(km_json.encode()).hexdigest()}
open(sys.argv[2], 'w').write(json.dumps(res, separators=(',', ':')))
print('written', sys.argv[2], 'id', res['id'], 'md5', res['MD5'])
