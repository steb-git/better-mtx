import sys, struct
sys.path.insert(0, sys.argv[1])
import mtxre as m
for s in (0x5AFCEB, 0x5AFD13, 0x5AFD2D, 0x5B0DA7, 0x5B0DD2):
    b = m.img[s-m.BASE]; t = s + 5 + struct.unpack_from('<i', m.img, s+1-m.BASE)[0]
    print(hex(s), hex(b), hex(t))
