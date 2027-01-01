# SPDX-License-Identifier: GPL-2.0-or-later
"""Run the walker emitted by check_gpu.sh with TLOU2_TEST_ARM_CODE set."""
from pathlib import Path
import struct
import sys
from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM
from unicorn.arm64_const import UC_ARM64_REG_X0, UC_ARM64_REG_X1, UC_ARM64_REG_LR, UC_ARM64_REG_SP, UC_ARM64_REG_PC
code=Path(sys.argv[1]).read_bytes()
u=Uc(UC_ARCH_ARM64,UC_MODE_ARM)
u.mem_map(0x10000,0x60000)
u.mem_write(0x10000,code)
for n in range(256):
    src=0x30000+n*16
    values=[(n*65537+119*i)&0xffffffff for i in range(32)]
    u.mem_write(src,struct.pack('<32I',*values))
    u.mem_write(0x20000,struct.pack('<Q',src | (n<<48)))
    u.mem_write(0x40000,b'\xcd'*160)
    for reg,x in [(UC_ARM64_REG_X0,0x20000),(UC_ARM64_REG_X1,0x40000),
                  (UC_ARM64_REG_SP,0x60000),(UC_ARM64_REG_LR,0x18000)]:
        u.reg_write(reg,x)
    u.emu_start(0x10000,0x18000,count=2048)
    assert u.reg_read(UC_ARM64_REG_PC)==0x18000
    assert u.reg_read(UC_ARM64_REG_SP)==0x60000
    expected=[0xcdcdcdcd]*40
    for i in range(9):
        expected[2*i]=values[2+i]
        expected[2*i+1]=values[16+i]
    for i in (11,4,12,3,8,16):
        expected[18+i]=values[i]
    assert list(struct.unpack('<40I',u.mem_read(0x40000,160)))==expected
print('256 ARM64 walks, 6144 output values and untouched guard words OK')
