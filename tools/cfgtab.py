import struct, pefile
pe = pefile.PE(r'C:\Games\MTX\Config.exe'); img = pe.get_memory_mapped_image(); B = pe.OPTIONAL_HEADER.ImageBase
for w, fmt in ((4,'<I'),(2,'<H')):
    pat = b''.join(struct.pack(fmt, v) for v in (1015,1016,1017,1018))
    i = img.find(pat)
    while i >= 0:
        vals = [struct.unpack_from(fmt, img, i + k*w)[0] for k in range(24)]
        print(f'width {w} at {B+i:08X}: {vals}')
        i = img.find(pat, i+1)
# also: immediates in code (push/mov imm) sequence
