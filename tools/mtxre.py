"""Small static-analysis helper for MTX.exe (x86, no relocation surprises: base 0x400000).

  re.py imports [filter]            list imports with IAT addresses
  re.py xref <va|import-name>       find code referencing an address (call/jmp/mov/push imm)
  re.py dis <va> [count]            linear disassembly from va
  re.py func <va>                   disassemble until ret (follows nothing)
  re.py find <hex bytes>            find byte pattern, print VAs
  re.py str <text>                  find ASCII string and code that references it
"""
import struct
import sys

import capstone
import pefile

EXE = r'C:\Games\MTX\Game\MTX.exe'
pe = pefile.PE(EXE)
BASE = pe.OPTIONAL_HEADER.ImageBase
img = pe.get_memory_mapped_image()
md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
md.detail = False
text = next(s for s in pe.sections if s.Name.startswith(b'.text'))
T0 = BASE + text.VirtualAddress
T1 = T0 + text.Misc_VirtualSize


def imports():
    out = {}
    for d in pe.DIRECTORY_ENTRY_IMPORT:
        for i in d.imports:
            nm = (i.name or f'ord{i.ordinal}'.encode()).decode()
            out[f'{d.dll.decode()}!{nm}'] = i.address
    return out


def find(pat):
    res, i = [], 0
    while True:
        i = img.find(pat, i)
        if i < 0:
            return res
        res.append(BASE + i); i += 1


def xref(va):
    """Any 4-byte occurrence of va inside .text, plus rel32 call/jmp targets."""
    le = struct.pack('<I', va)
    hits = [h for h in find(le) if T0 <= h < T1]
    tb = img[text.VirtualAddress:text.VirtualAddress + text.Misc_VirtualSize]
    for i in range(len(tb) - 5):
        if tb[i] in (0xE8, 0xE9):
            tgt = T0 + i + 5 + struct.unpack_from('<i', tb, i + 1)[0]
            if tgt == va:
                hits.append(T0 + i + 1)
    return sorted(set(hits))


def insn_containing(addr):
    """Back up a few bytes to find the instruction that contains addr."""
    for back in range(1, 12):
        st = addr - back
        for ins in md.disasm(img[st - BASE:st - BASE + 16], st, 1):
            if ins.address <= addr < ins.address + ins.size:
                return ins
    return None


def dis(va, count=40, until_ret=False):
    off = va - BASE
    n = 0
    for ins in md.disasm(img[off:off + 0x4000], va):
        print(f'{ins.address:08X}  {ins.bytes.hex():<20} {ins.mnemonic} {ins.op_str}')
        n += 1
        if until_ret and ins.mnemonic in ('ret', 'retn') or (not until_ret and n >= count):
            break


def func_start(va):
    """Heuristic: scan back for int3/nop padding or ret before a push ebp / sub esp."""
    for a in range(va, va - 0x4000, -1):
        b0 = img[a - BASE - 1]
        if b0 in (0xCC, 0xC3, 0x90) and img[a - BASE] in (0x55, 0x83, 0x81, 0x56, 0x53, 0x57, 0x6A, 0x8B, 0x64, 0xA1, 0x51):
            return a
    return None


def main():
    cmd, args = sys.argv[1], sys.argv[2:]
    if cmd == 'imports':
        for k, v in imports().items():
            if not args or args[0].lower() in k.lower():
                print(f'{v:08X}  {k}')
    elif cmd == 'xref':
        a = args[0]
        va = int(a, 16) if all(c in '0123456789abcdefABCDEFx' for c in a) else next(v for k, v in imports().items() if k.endswith('!' + a))
        for h in xref(va):
            ins = insn_containing(h)
            fs = func_start(h)
            print(f'{h:08X}  func~{fs or 0:08X}  {ins.mnemonic + " " + ins.op_str if ins else "?"}')
    elif cmd == 'dis':
        dis(int(args[0], 16), int(args[1]) if len(args) > 1 else 40)
    elif cmd == 'func':
        dis(int(args[0], 16), until_ret=True)
    elif cmd == 'find':
        for h in find(bytes.fromhex(args[0])):
            print(f'{h:08X}')
    elif cmd == 'str':
        for h in find(args[0].encode() + b'\0'):
            print(f'string at {h:08X}')
            for x in xref(h):
                ins = insn_containing(x)
                print(f'   ref {x:08X} func~{func_start(x) or 0:08X}  {ins.mnemonic + " " + ins.op_str if ins else "?"}')


if __name__ == '__main__':
    main()
