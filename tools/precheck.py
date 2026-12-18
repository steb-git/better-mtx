import sys
sys.path.insert(0, sys.argv[1])
from thpre import read_pre
_, a = read_pre(sys.argv[2]); _, b = read_pre(sys.argv[3]); _, c = read_pre(sys.argv[4])
diff = lambda x, y: [e['name'] for e, f in zip(x, y) if (e['name'], e['crc'], e['data']) != (f['name'], f['crc'], f['data'])]
print('roundtrip entry diffs:', diff(a, b))
print('patched entry diffs:  ', diff(a, c))
print('compressed entries:', sum(1 for e in a if e['csize']), 'of', len(a))
