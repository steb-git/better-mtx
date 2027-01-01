"""Read-only comparison of original Xbox and PC scene archives.
Usage: python tools/compare_xbox_scenes.py xbox.iso PC/data/pre --pc-qb PC/data/pre/qb.pre
Prints filenames, counts and equality results, never extracted game content.
"""
import argparse
import pathlib
import struct
import gzip
import collections
import thpre

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("xbox_iso", type=pathlib.Path)
parser.add_argument("pc_pre", type=pathlib.Path)
parser.add_argument("--pc-qb", type=pathlib.Path, required=True,
                    help="Unmodified retail PC qb.pre (or its installer backup)")
args = parser.parse_args()
pc = args.pc_pre
f = args.xbox_iso.open("rb")
f.seek(0x10000)
descriptor = f.read(32)
if descriptor[:20] != b"MICROSOFT*XBOX*MEDIA":
    raise ValueError("Expected an XDVDFS image with descriptor at 0x10000")
root,sz = struct.unpack_from("<II", descriptor, 20)
def directory(sec,size,path):
 f.seek(sec*2048);b=f.read(size);seen=set();out=[]
 def w(o):
  if o in seen or o+14>len(b):return
  seen.add(o);l,r,s,z,a,n=struct.unpack_from('<HHIIBB',b,o)
  if l:w(l*4)
  name=b[o+14:o+14+n].decode('latin1')
  if n:out.append((path+'/'+name,s,z,a))
  if r:w(r*4)
 w(0);return out
_,ds,dz,_=next(x for x in directory(root,sz,'') if x[0]=='/data');_,ps,pz,_=next(x for x in directory(ds,dz,'/data') if x[0]=='/data/pre')
items={pathlib.PurePosixPath(n).name.lower():(s,z) for n,s,z,a in directory(ps,pz,'/data/pre') if not a&16}
def pre(b):
 total,ver,magic,count=struct.unpack_from('<IHHI',b)
 assert magic==0xabcd
 o=12;out={}
 for _ in range(count):
  z,c,l,crc=struct.unpack_from('<IIII',b,o);o+=16
  name=b[o:o+l].split(b'\0')[0].decode('latin1').lower();o+=l
  raw=b[o:o+(c or z)];o+=((c or z)+3)&~3
  data=thpre.lzss_decode(raw,z) if c else raw
  assert len(data)==z
  out[name]=data
 return out
counts=collections.Counter()
pcfiles={p.name.lower():p for p in pc.iterdir() if p.is_file()}
for name,(s,z) in sorted(items.items()):
 if not name.endswith(('scn.prx','scn_net.prx')):continue
 key=name[:-4]+'zpre'
 if key not in pcfiles:
  print('MISSING_PC',name,flush=True);counts['missing_packs']+=1;continue
 f.seek(s*2048);x=pre(f.read(z));p=pre(gzip.decompress(pcfiles[key].read_bytes()))
 a=set(x);b=set(p);diff=[(n,len(x[n]),len(p[n])) for n in a&b if x[n]!=p[n]]
 same=len(a&b)-len(diff);counts['packs']+=1;counts['identical_entries']+=same;counts['different_entries']+=len(diff);counts['unmatched_entries']+=len(a^b)
 print(name,'identical',same,'different',diff,'Xbox_only',sorted(a-b),'PC_only',sorted(b-a),flush=True)
print('TOTAL',dict(counts))
# Report only equality and size for graphics-related QB entries.
s,z=items['qb.prx'];f.seek(s*2048);x=pre(f.read(z))
p=pre(args.pc_qb.read_bytes())
for n in sorted(set(x)&set(p)):
 if any(k in n for k in ('lighting','camera','levels.qb','particlesys','bikeshadows','motoxgamemodes')):
  print('QB',n,len(x[n]),len(p[n]),'IDENTICAL' if x[n]==p[n] else 'DIFFERENT',flush=True)

f.close()
