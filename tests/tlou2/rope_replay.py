"""Replay the guest guard from a local prepared image. No game data is stored."""
from pathlib import Path
import tempfile, subprocess, struct, ctypes, sys
from unicorn import Uc, UC_ARCH_X86, UC_MODE_64
from unicorn.x86_const import *
root=Path(__file__).resolve().parents[2]
start=0x2580d50
end=0x2580f8f
helper=0x5000000
buf=ctypes.create_string_buffer(helper+4096)
with tempfile.TemporaryDirectory() as td:
    so=Path(td)/'check.so'
    subprocess.run(['cc','-I',root/'src','-fPIC','-shared','-x','c','-','-o',so],check=True,
        input=b'#include "tlou2_rope.h"\nint test(unsigned char* p){return tlou_rope_guard(p,0x4800000,0x5000000);}')
    check=ctypes.CDLL(str(so)).test
    for name in ['eboot.elf','boot-linked.bin']:
        data=(Path(sys.argv[1])/name).read_bytes()
        off=16384 if name.endswith('.elf') else len(data)-struct.unpack_from('<Q',data,8)[0]
        buf[start:end]=data[off+start:off+end]
        assert check(buf)==1
        assert check(buf)==0
        buf[start:end]=data[off+start:off+end]
        buf[start+38]=bytes([buf[start+38][0]^1])
        assert check(buf)==0
        buf[start:end]=data[off+start:off+end]
        assert check(buf)==1
    obj=Path(td)/'rope.o'
    subprocess.run(['as','--64',root/'tools/tlou2/rope.S','-o',obj],check=True)
    subprocess.run(['objcopy','-j','.text','-O','binary',obj,Path(td)/'raw'],check=True)
    asm=(Path(td)/'raw').read_bytes()
    assert len(asm)==174 and asm[:165]==buf[helper:helper+165]
u=Uc(UC_ARCH_X86,UC_MODE_64)
u.mem_map(0x2580000,4096)
u.mem_map(helper,4096)
u.mem_map(0x100000,0x10000)
u.mem_write(start,buf[start:end])
u.mem_write(helper,buf[helper:helper+174])
u.mem_write(0x1001c8,struct.pack('<Q',0x102000))
for n in (1,2,999,1000):
    for value,prev in [(1.,4.),(float('nan'),4.),(float('inf'),4.),(float('-inf'),float('nan'))]:
        current=struct.pack('<4f',1,2,value,8)
        previous=struct.pack('<4f',4,5,prev,9)
        u.mem_write(0x101030,current)
        u.mem_write(0x102030,previous)
        for reg,x in [(UC_X86_REG_RSP,0x10f000),(UC_X86_REG_RAX,0x101000),
                      (UC_X86_REG_R13,48),(UC_X86_REG_RDI,0x100000)]:
            u.reg_write(reg,x)
        u.emu_start(0x2580ee3,0x2580ef0,count=8)
        for i in range(1,n+1):
            u.reg_write(UC_X86_REG_EFLAGS,0x47 if i<n or n==1000 else 2)
            target=0x2580ef0 if i<n else 0x2580f7c
            u.emu_start(0x2580f76,target,count=64)
            assert u.reg_read(UC_X86_REG_RIP)==target
        assert u.reg_read(UC_X86_REG_RSP)==0x10f000
        restored=n==1000 and value!=1. and prev==4.
        assert u.mem_read(0x101030,16)==(previous if restored else current)
        assert u.mem_read(0x102030,16)==previous
print('16 rope paths, stack, expected guest code and rejection checks OK')
