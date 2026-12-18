import struct, pefile, sys
pe = pefile.PE(r'C:\Games\MTX\Config.exe')
img = pe.get_memory_mapped_image(); BASE = pe.OPTIONAL_HEADER.ImageBase
def wstr(b, o):
    if struct.unpack_from('<H', b, o)[0] == 0xFFFF: return struct.unpack_from('<H', b, o+2)[0], o+4
    e = o
    while struct.unpack_from('<H', b, e)[0]: e += 2
    return b[o:e].decode('utf-16le'), e+2
for t in pe.DIRECTORY_ENTRY_RESOURCE.entries:
    if t.id != 5: continue
    for d in t.directory.entries:
        for l in d.directory.entries:
            b = pe.get_data(l.data.struct.OffsetToData, l.data.struct.Size)
            if struct.unpack_from('<HH', b, 0) != (1, 0xFFFF): continue  # DLGTEMPLATEEX only
            n = struct.unpack_from('<H', b, 16)[0]
            o = 26
            for _ in range(3): _, o = wstr(b, o)
            style = struct.unpack_from('<I', b, 12)[0]
            if style & 0x40: o += 6; _, o = wstr(b, o)
            items = []
            for _ in range(n):
                o = (o + 3) & ~3
                cid = struct.unpack_from('<I', b, o+20)[0]; o += 24
                cls, o = wstr(b, o); txt, o = wstr(b, o)
                extra = struct.unpack_from('<H', b, o)[0]; o += 2 + extra
                items.append((cid, cls, txt))
            if any(isinstance(t,str) and 'Clutch' in t for _,_,t in items):
                print('dialog', d.id)
                for cid, cls, txt in items: print(f'  id={cid:5} cls={cls} text={txt!r}')
