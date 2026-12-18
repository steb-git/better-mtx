import sys, struct
sys.path.insert(0, sys.argv[1])
import mtxre as m
KB = 0x79F128   # keyboard slot array base (k0 = +0)
def target_desc(t):
    ins = next(m.md.disasm(m.img[t-m.BASE:t-m.BASE+16], t, 1))
    s = f'{ins.mnemonic} {ins.op_str}'
    if 'dword ptr [0x79f' in s:
        a = int(s.split('[')[1].rstrip(']'), 16)
        return f'k{(a-KB)//4}'
    return s
for name, idx_tab, jmp_tab, n in (('bl=1', 0x56A314, 0x56A304, 0x18), ('bl=0', 0x56A358, 0x56A32C, 0x17)):
    print(name)
    for b in range(n):
        j = m.img[idx_tab - m.BASE + b]
        t = struct.unpack_from('<I', m.img, jmp_tab - m.BASE + 4*j)[0]
        print(f'  button {b:2}: {target_desc(t)}')
