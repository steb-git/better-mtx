import sys, struct
sys.path.insert(0, sys.argv[1])
import mtxre as m
def s(va):
    o = va - m.BASE
    if not (0 <= o < len(m.img)): return None
    e = m.img.find(b'\0', o); t = m.img[o:e]
    return t.decode() if 2 < len(t) < 60 and all(32 < c < 127 for c in t) else None
a = 0x65B888
while True:
    nm, fn = struct.unpack_from('<II', m.img, a - m.BASE)
    n = s(nm)
    if not n: break
    if any(k in n.lower() for k in sys.argv[2].split(',')): print(f'{a:08X} {n:40} {fn:08X}')
    a += 8
