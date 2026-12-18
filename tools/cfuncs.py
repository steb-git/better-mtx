import sys, struct
sys.path.insert(0, sys.argv[1])
import mtxre as m
def s(va):
    o = va - m.BASE
    if not (0 <= o < len(m.img)): return None
    e = m.img.find(b'\0', o)
    t = m.img[o:e]
    return t.decode() if 2 < len(t) < 60 and all(32 < c < 127 for c in t) else None
# dump CFunction table around 0x65D8E0: pairs (name*, func*)
start = 0x65D8E0
# walk backwards to table start
a = start
while s(struct.unpack_from('<I', m.img, a - 8 - m.BASE)[0]):
    a -= 8
n = 0
rows = []
while True:
    nm, fn = struct.unpack_from('<II', m.img, a - m.BASE)
    if not s(nm): break
    rows.append((a, s(nm), fn)); a += 8; n += 1
print('table', hex(rows[0][0]), 'entries', n)
for a, nm, fn in rows:
    if any(k in nm.lower() for k in ('vibrat','actuat','rumble','shake','pad','controller','input','revs','engine','sound','sfx','announc','land','crash','bail')):
        print(f'{a:08X}  {nm:40} {fn:08X}')
