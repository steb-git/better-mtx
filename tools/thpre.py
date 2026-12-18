"""Extract / rebuild Neversoft THUG-engine .pre archives (as used by MTX Mototrax).

Layout (little endian):
  u32 total_size, u16 version, u16 magic(0xABCD), u32 count
  per entry: u32 size, u32 csize (0 = stored), u32 name_len, u32 name_crc,
             name[name_len] (NUL padded), data[csize or size] padded to 4
Compressed entries use Neversoft LZSS (4096 window, 18 max match, threshold 2).
"""
import os
import struct
import sys


def lzss_decode(src, out_size):
    N, F, TH = 4096, 18, 2
    ring = bytearray(N)
    r = N - F
    out = bytearray()
    i = flags = 0
    while len(out) < out_size and i < len(src):
        flags >>= 1
        if not flags & 0x100:
            flags = src[i] | 0xFF00
            i += 1
        if flags & 1:
            c = src[i]; i += 1
            out.append(c); ring[r] = c; r = (r + 1) & (N - 1)
        else:
            if i + 1 >= len(src):
                break
            lo, hi = src[i], src[i + 1]; i += 2
            pos = lo | ((hi & 0xF0) << 4)
            ln = (hi & 0x0F) + TH + 1
            for k in range(ln):
                c = ring[(pos + k) & (N - 1)]
                out.append(c); ring[r] = c; r = (r + 1) & (N - 1)
    return bytes(out[:out_size])


def read_pre(path):
    b = open(path, 'rb').read()
    total, ver, magic, count = struct.unpack_from('<IHHI', b, 0)
    if magic != 0xABCD:
        raise ValueError(f'{path}: bad magic {magic:#x}')
    off = 12
    entries = []
    for _ in range(count):
        size, csize, nlen, crc = struct.unpack_from('<IIII', b, off)
        off += 16
        name = b[off:off + nlen].split(b'\0', 1)[0].decode('latin-1')
        off += nlen
        stored = csize or size
        raw = b[off:off + stored]
        off += (stored + 3) & ~3
        data = lzss_decode(raw, size) if csize else raw
        entries.append({'name': name, 'crc': crc, 'data': data, 'raw': raw, 'size': size, 'csize': csize})
    return ver, entries


def write_pre(path, ver, entries):
    """Rebuild with every entry stored uncompressed (the engine accepts csize=0)."""
    body = bytearray()
    for e in entries:
        nm = e['name'].encode('latin-1') + b'\0'
        nm += b'\0' * (-len(nm) % 4)
        if e.get('raw') is not None:  # untouched: keep original (possibly compressed) bytes
            size, csize, blob = e['size'], e['csize'], e['raw']
        else:
            size, csize, blob = len(e['data']), 0, e['data']
        body += struct.pack('<IIII', size, csize, len(nm), e['crc'])
        body += nm + blob + b'\0' * (-len(blob) % 4)
    hdr = struct.pack('<IHHI', 12 + len(body), ver, 0xABCD, len(entries))
    open(path, 'wb').write(hdr + body)


def main():
    cmd = sys.argv[1]
    if cmd == 'x':  # thpre.py x archive.pre outdir
        ver, entries = read_pre(sys.argv[2])
        out = sys.argv[3]
        for e in entries:
            p = os.path.join(out, e['name'].replace('\\', os.sep))
            os.makedirs(os.path.dirname(p), exist_ok=True)
            open(p, 'wb').write(e['data'])
        print(f'version {ver}, {len(entries)} files -> {out}')
    elif cmd == 'r':  # thpre.py r original.pre replacement_dir out.pre
        ver, entries = read_pre(sys.argv[2])
        rdir = sys.argv[3]
        n = 0
        for e in entries:
            p = os.path.join(rdir, e['name'].replace('\\', os.sep))
            if os.path.exists(p):
                e['data'] = open(p, 'rb').read(); e['raw'] = None; n += 1
        write_pre(sys.argv[4], ver, entries)
        print(f'rebuilt {sys.argv[4]} with {n} replaced files')
    else:
        sys.exit('usage: thpre.py x <pre> <outdir> | r <pre> <dir> <out.pre>')


if __name__ == '__main__':
    main()
