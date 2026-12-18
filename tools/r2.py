import sys, struct
sys.path.insert(0, sys.argv[1])
import mtxre as m
for ch in 'BbCcMmNn':
    idx = m.img[0x5B0EF8 - m.BASE + (ord(ch) - 0x42)]
    tgt = struct.unpack_from('<I', m.img, 0x5B0EE0 - m.BASE + 4*idx)[0]
    print(ch, idx, hex(tgt))
