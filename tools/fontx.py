import sys, struct
sys.path.insert(0, sys.argv[1])
import thpre
hdr, entries = thpre.read_pre(sys.argv[2])
for e in entries:
    n = e['name']
    if 'Buttons' in n and n.endswith('.fnt.xbx') and 'Ngc' not in n:
        d = e['data']
        open(sys.argv[3] + '\\' + n.split('\\')[-1], 'wb').write(d)
        nchars, h, base = struct.unpack_from('<III', d, 0)
        print(n, 'nchars', nchars, 'h', h, 'base', base)
        off = 12
        chars = []
        for i in range(nchars):
            bl, code = struct.unpack_from('<hH', d, off); off += 4
            chars.append(code)
        print('  codes:', ' '.join(f'{c:02X}' for c in chars))
        print('  next bytes:', d[off:off+32].hex(' '))
