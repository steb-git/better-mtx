import sys
a=open(sys.argv[1],'rb').read(); b=open(sys.argv[2],'rb').read()
print('len', len(a), len(b))
i=next((k for k in range(min(len(a),len(b))) if a[k]!=b[k]), None)
print('first diff', i)
if i is not None:
    s=max(0,i-48); print(a[s:i+32].hex(' ')); print(b[s:i+32].hex(' '))
