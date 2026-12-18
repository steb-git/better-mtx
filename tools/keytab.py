import sys, struct
sys.path.insert(0, sys.argv[1])
import mtxre as m
for base in (0x6492F8, 0x6499AC):
    o = base - m.BASE - 0x100
    chunk = m.img[o:o+0x300]
    strs = [s.decode('latin-1') for s in chunk.split(b'\0') if s]
    print(hex(base), strs[:80])
    print('xref:', [hex(x) for x in m.xref(base)], 'ptr refs:', [hex(x) for x in m.find(struct.pack('<I', base))])
