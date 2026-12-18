import pefile, capstone
pe = pefile.PE(r'C:\Games\MTX\Config.exe'); img = pe.get_memory_mapped_image(); B = pe.OPTIONAL_HEADER.ImageBase
t = next(s for s in pe.sections if s.Name.startswith(b'.text'))
md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
ids = {1015,1016,1017,1018,1025,1027,1031,1035,1118,1037,1039,1041,1112,1114,1048,1052,1074,1095,1097,1099,1117,1120,
       1061,1063,1065,1101,1103,1105,1107,1110,1122,1121,1124,1125,1126,1132,1134,1136,1138}
seq = []
for ins in md.disasm(img[t.VirtualAddress:t.VirtualAddress+t.Misc_VirtualSize], B+t.VirtualAddress):
    if ins.mnemonic in ('push','mov','cmp') and ins.op_str.split(', ')[-1].startswith('0x'):
        try: v = int(ins.op_str.split(', ')[-1], 16)
        except ValueError: continue
        if v in ids: seq.append((ins.address, v))
# print runs (gaps < 0x40 bytes)
run = []
for a, v in seq:
    if run and a - run[-1][0] > 0x60:
        if len(run) >= 8: print(f'{run[0][0]:08X}: {[x[1] for x in run]}')
        run = []
    run.append((a, v))
if len(run) >= 8: print(f'{run[0][0]:08X}: {[x[1] for x in run]}')
