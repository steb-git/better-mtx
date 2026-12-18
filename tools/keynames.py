import sys, struct
sys.path.insert(0, sys.argv[1])
import mtxre as m
def wstr_at(va):
    o = va - m.BASE; e = o
    while m.img[e:e+2] != b'\0\0': e += 2
    return m.img[o:e].decode('utf-16le', 'replace')
pat = 'Spacebar'.encode('utf-16le') + b'\0\0'
for h in m.find(pat):
    print(f'Spacebar at {h:08X}')
    # walk the neighbouring wide strings
    o = h - m.BASE - 0x200
    region = m.img[o:o + 0x600]
    s = region.decode('utf-16le', 'replace').split('\0')
    print('  nearby:', [x for x in s if 1 < len(x) < 20][:60])
    refs = m.find(struct.pack('<I', h))
    print('  ptr refs:', [hex(x) for x in refs])
    for x in m.xref(h): print('  code ref', hex(x))
