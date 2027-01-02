import random
limit=1<<40
def old(lo,hi,offset):
    return ((lo|(hi<<32))+((offset*4)&0xffffffff))&(limit-1)
def new(lo,hi,offset,absolute):
    base=lo|((hi if absolute else hi&0xffff)<<32)
    address=base+offset*4
    return address if 0<base<limit and 0<address<limit and address%4==0 else None
assert old(0x1000,0,0x40000000)==0x1000
assert new(0x1000,0,0x40000000,False)==0x100001000
assert old(0,0x100,1)==4
assert new(0,0x100,1,True) is None
assert new(0x4000,0xdead0010,3,False)==0x100000400c
assert new(0x4000,0xdead0010,3,True) is None
assert new(0xfffffffc,0xff,1,True) is None
assert new(3,0,0,True) is None
assert new(0,0,0x400,True) is None # null descriptor cannot become non-null by offset
r=random.Random(63); aliases=0
for _ in range(100000):
    lo=r.getrandbits(30)*4; hi=r.randrange(256); off=r.getrandbits(32)
    exact=(hi<<32)+lo+4*off
    value=new(lo,hi,off,True)
    assert value==(exact if 0<((hi<<32)+lo) and exact<limit else None)
    aliases+=value!=old(lo,hi,off)
print(f'R62 address arithmetic: {aliases}/100000 wrap/alias disagreements; R63 reference exact')
for p in (16384,65536):
    for addr in (4,p-4,p,limit-4):
        entry=(addr//p)*8
        assert 0<=entry<(limit//p)*8
print('Physical table bounds OK for 16 and 64 KiB pages')
