"""Disassemble THUG-engine compiled QB scripts into readable text.

Prints one source line per EOL token, with names resolved from each file's
checksum table (token 0x2B) plus any extra tables passed via --names.
Byte offsets are printed so patches can be made in place.
"""
import struct
import sys

SIMPLE = {
    0x03: '{', 0x04: '}', 0x05: '[', 0x06: ']', 0x07: '=', 0x08: '.',
    0x09: ',', 0x0E: '(', 0x0F: ')', 0x12: '<', 0x13: '<=', 0x14: '>',
    0x15: '>=', 0x0A: '-', 0x0B: '+', 0x0C: '/', 0x0D: '*', 0x11: '==',
    0x20: 'begin', 0x21: 'repeat', 0x22: 'break', 0x23: 'script',
    0x24: 'endscript', 0x25: 'if', 0x26: 'else', 0x27: 'endif',
    0x28: 'return', 0x2C: '<...>', 0x2D: '$', 0x32: 'OR', 0x33: 'AND',
    0x39: 'NOT', 0x3C: 'switch', 0x3D: 'endswitch', 0x3E: 'case',
    0x3F: 'default', 0x42: ':', 0x10: 'IS', 0x29: '?29', 0x2A: '?2A',
    0x30: 'random_no_repeat', 0x31: 'random_permute', 0x34: 'XOR',
    0x35: 'SHIFTLEFT', 0x36: 'SHIFTRIGHT', 0x38: 'random_range2',
    0x2F: 'random_range', 0x3A: 'AND', 0x3B: 'OR',
}


def collect_names(b):
    names = {}
    i = 0
    while True:
        j = b.find(b'\x2b', i)
        if j < 0 or j + 6 > len(b):
            break
        k = b.find(b'\0', j + 5)
        if k > j + 5:
            s = b[j + 5:k]
            if all(32 <= c < 127 for c in s):
                names[struct.unpack_from('<I', b, j + 1)[0]] = s.decode()
        i = j + 1
    return names


def dis(b, names):
    i = 0
    line = []
    start = 0
    out = []
    n = lambda c: names.get(c, f'#{c:08X}')
    while i < len(b):
        t = b[i]; i += 1
        if t == 0x00:   # end of file, or a stray padding byte mid-file (MotoxNewControllerUnplugged.qb)
            if not any(b[i:]):
                break
            continue
        if t == 0x01:
            out.append((start, ' '.join(line))); line = []; start = i
        elif t == 0x02:
            i += 4
            out.append((start, ' '.join(line))); line = []; start = i
        elif t == 0x16:
            line.append(n(struct.unpack_from('<I', b, i)[0])); i += 4
        elif t == 0x17:
            line.append(str(struct.unpack_from('<i', b, i)[0])); i += 4
        elif t == 0x1A:
            line.append(f'{struct.unpack_from("<f", b, i)[0]:g}'); i += 4
        elif t in (0x1B, 0x1C):
            ln = struct.unpack_from('<I', b, i)[0]; i += 4
            s = b[i:i + ln - 1].decode('latin-1'); i += ln
            line.append(('"%s"' if t == 0x1B else "'%s'") % s)
        elif t == 0x1E:
            line.append('(%g,%g,%g)' % struct.unpack_from('<fff', b, i)); i += 12
        elif t == 0x1F:
            line.append('(%g,%g)' % struct.unpack_from('<ff', b, i)); i += 8
        elif t == 0x2B:
            k = b.find(b'\0', i + 4); i = k + 1
        elif t in (0x47, 0x48, 0x49):
            line.append({0x47: 'if', 0x48: 'else', 0x49: 'endif'}[t]); i += 2
        elif t == 0x2E:
            i += 4; line.append('jump')
        elif t == 0x40 or t == 0x41:  # random / random2: u32 count + weights + offsets
            cnt = struct.unpack_from('<I', b, i)[0]; i += 4 + cnt * 2 + cnt * 4
            line.append('random')
        elif t in SIMPLE:
            line.append(SIMPLE[t])
        else:
            line.append(f'?{t:02X}')
    if line:
        out.append((start, ' '.join(line)))
    return out


def main():
    sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    paths = [a for a in sys.argv[1:] if not a.startswith('--')]
    names = {}
    datas = [(p, open(p, 'rb').read()) for p in paths]
    for _, d in datas:
        names.update(collect_names(d))
    for p, d in datas:
        print(f'=== {p}')
        for off, text in dis(d, names):
            if text:
                print(f'{off:06X}  {text}')


if __name__ == '__main__':
    main()
