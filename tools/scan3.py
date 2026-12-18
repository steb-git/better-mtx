import sys, re
sys.path.insert(0, sys.argv[1])
import mtxre as m
lo, hi = 0x5F6AC3, 0x5F6FC6
args = []
for ins in m.md.disasm(m.img[lo-m.BASE:hi-m.BASE], lo):
    s = ins.op_str
    mm = re.search(r'\[e\w\w \+ (0x79f[0-9a-f]+)\]', s)
    if ins.mnemonic == 'mov' and mm:
        args.append(int(mm.group(1), 16) - 0x79F188)
    elif ins.mnemonic == 'call':
        tgt = s
        if tgt in ('0x5f6640', '0x5f6360'):
            kind = 'AXIS' if tgt == '0x5f6640' else 'BTN '
            pend = (kind, [f'+{a:#x}' for a in args[-2:]] if kind == 'AXIS' else [f'+{args[-1]:#x}'])
        args = []
    elif ins.mnemonic in ('mov', 'or') and 'esi +' in s and ('ptr [esi' in s.split(',')[0]):
        try:
            print(f'{ins.address:08X}  {pend[0]} slot{pend[1]} -> {ins.mnemonic} {s}')
        except NameError:
            pass
    elif ins.mnemonic == 'and' and s.startswith('eax, 0x') :
        print(f'{ins.address:08X}      (mask {s})')
