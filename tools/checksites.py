import sys, struct
sys.path.insert(0, sys.argv[1])
import mtxre as m
def rd(va, n): return m.img[va-m.BASE:va-m.BASE+n]
def call_target(site): return site + 5 + struct.unpack_from('<i', m.img, site+1-m.BASE)[0]
print('56A61F', rd(0x56A61F,5).hex(), hex(call_target(0x56A61F)))
print('5AFD13', rd(0x5AFD13,5).hex(), hex(call_target(0x5AFD13)))
print('5AFD2D', rd(0x5AFD2D,5).hex(), hex(call_target(0x5AFD2D)))
print('5AFD35', rd(0x5AFD35,5).hex(), '-> jmp target', hex(0x5AFD35 + 2 + 0x7C))
print('633214', rd(0x633214,12))
