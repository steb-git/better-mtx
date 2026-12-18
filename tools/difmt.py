import sys, struct
sys.path.insert(0, sys.argv[1])
import mtxre as m
rd = lambda va, n=4: struct.unpack_from('<I', m.img, va - m.BASE)[0]
fmt = 0x644444
dwSize, objSize, flags, dataSize, nObjs, rg = struct.unpack_from('<6I', m.img, fmt - m.BASE)
print(f'DIDATAFORMAT size={dwSize} objsize={objSize} flags={flags:#x} datasize={dataSize} nobjs={nObjs} rgodf={rg:#x}')
G = {
 'A36D02E0-C9F3-11CF-BFC7-444553540000':'XAxis','A36D02E1-C9F3-11CF-BFC7-444553540000':'YAxis','A36D02E2-C9F3-11CF-BFC7-444553540000':'ZAxis',
 'A36D02F4-C9F3-11CF-BFC7-444553540000':'RxAxis','A36D02F5-C9F3-11CF-BFC7-444553540000':'RyAxis','A36D02E3-C9F3-11CF-BFC7-444553540000':'RzAxis',
 'A36D02E4-C9F3-11CF-BFC7-444553540000':'Slider','A36D02F2-C9F3-11CF-BFC7-444553540000':'POV','A36D02F0-C9F3-11CF-BFC7-444553540000':'Button',
}
import uuid
for i in range(nObjs):
    pg, ofs, typ, fl = struct.unpack_from('<4I', m.img, rg + i*16 - m.BASE)
    g = G.get(str(uuid.UUID(bytes_le=m.img[pg-m.BASE:pg-m.BASE+16])).upper(), 'any') if pg else 'any'
    print(f'  obj{i:2} guid={g:7} ofs={ofs:3} type={typ:#010x} flags={fl:#x}')
