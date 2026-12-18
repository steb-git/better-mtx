import sys
sys.path.insert(0, sys.argv[1])
import mtxre as m
lo, hi = 0x401000 - m.BASE, 0x616000 - m.BASE
blob = bytes(m.img[lo:hi])
seen = set()
i = blob.find(b'\x0c\x01\x00\x00')
while i >= 0:
    va = 0x401000 + i
    for back in range(2, 8):
        start = va - back
        ins = next(m.md.disasm(bytes(m.img[start-m.BASE:start-m.BASE+16]), start, 1), None)
        if ins and ins.address + ins.size >= va + 4 and '0x10c]' in ins.op_str and ins.mnemonic.startswith('mov') and 'byte' in ins.op_str:
            if start not in seen:
                seen.add(start); print(f'{start:08X} {ins.mnemonic} {ins.op_str}')
            break
    i = blob.find(b'\x0c\x01\x00\x00', i + 1)
