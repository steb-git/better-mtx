import sys, struct
sys.path.insert(0, sys.argv[1])
import mtxre as m
def ok(a):
    nm, fn = struct.unpack_from('<II', m.img, a - m.BASE)
    return 0x600000 < nm < 0x700000 and 0x401000 <= fn < 0x600000
a = 0x65B888
while ok(a - 8): a -= 8
print('start', hex(a))
pat = struct.pack('<I', a); o = 0
while (o := m.img.find(pat, o)) >= 0: print('ref', hex(m.BASE + o)); o += 1
for v in (0x65E1F0,):
    pat = struct.pack('<I', v); o = 0
    while (o := m.img.find(pat, o)) >= 0: print('end ref', hex(m.BASE + o)); o += 1
