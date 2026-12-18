import re, zlib, sys
txt = open(sys.argv[1], encoding='utf-8', errors='replace').read()
names = set(re.findall(r'\b[A-Za-z_][A-Za-z0-9_]{2,40}\b', txt))
targets = {0xF7AA020C, 0xC71FD904, 0x3816536E}
for n in sorted(names):
    c = zlib.crc32(n.lower().encode()) ^ 0xFFFFFFFF
    if c in targets: print(f'{c:08X} {n}')
print('checked', len(names))
