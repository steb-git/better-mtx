import sys
sys.path.insert(0, sys.argv[1])
import mtxre as m
print('callers of 5F6410:')
for h in m.xref(0x5F6410): print(f'  {h:08X}')
# scan all text for byte tests against 0x80 at [reg+reg+disp] -> button reads
for ins in m.md.disasm(m.img[m.T0-m.BASE:m.T1-m.BASE], m.T0):
    if ins.mnemonic=='test' and ins.op_str.endswith(', 0x80') and 'byte ptr' in ins.op_str and '+ e' in ins.op_str and 0x5F0000 <= ins.address < 0x600000:
        print(f'{ins.address:08X}  test {ins.op_str}')
