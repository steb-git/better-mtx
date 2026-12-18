import sys
sys.path.insert(0, sys.argv[1])
import mtxre as m
lo, hi = 0x5F5000, 0x5F8000
for ins in m.md.disasm(m.img[lo-m.BASE:hi-m.BASE], lo):
    s = ins.op_str
    if ('0x80' in s and ins.mnemonic=='test') or '+ 0x24]' in s or '+ 0x20]' in s or ('cmp' in ins.mnemonic and any(f', 0x{v:x}' in s for v in (0xc,0x13,0x14,0x1b,0x1c,0x23,0x24,0x2b,0x2c))):
        print(f'{ins.address:08X}  {ins.mnemonic} {s}')
