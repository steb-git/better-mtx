import sys, struct, hashlib
p = sys.argv[1]
b = bytearray(open(p, 'rb').read())
pe = struct.unpack_from('<I', b, 0x3C)[0]
assert b[pe:pe+4] == b'PE\0\0'
ch_off = pe + 22
ch = struct.unpack_from('<H', b, ch_off)[0]
print(f'characteristics before: {ch:#06x}')
struct.pack_into('<H', b, ch_off, ch | 0x20)
# recompute PE checksum
cks_off = pe + 24 + 64
struct.pack_into('<I', b, cks_off, 0)
s = 0
data = bytes(b) + (b'\0' if len(b) % 2 else b'')
for (w,) in struct.iter_unpack('<H', data):
    s += w
    s = (s & 0xFFFF) + (s >> 16)
s = (s & 0xFFFF) + (s >> 16)
s += len(b)
struct.pack_into('<I', b, cks_off, s & 0xFFFFFFFF)
open(p, 'wb').write(b)
print(f'characteristics after:  {ch | 0x20:#06x}, checksum {s & 0xFFFFFFFF:#x}')
print('sha256', hashlib.sha256(b).hexdigest())
