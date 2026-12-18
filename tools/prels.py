import sys
sys.path.insert(0, sys.argv[1])
from thpre import read_pre
_, e = read_pre(sys.argv[2])
print([x['name'] for x in e if 'utton' in x['name']])
