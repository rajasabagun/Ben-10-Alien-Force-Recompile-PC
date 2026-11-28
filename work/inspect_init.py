import struct
from pathlib import Path
import capstone
d=Path('work/ben10-disc/sys/main.dol').read_bytes()
off=struct.unpack_from('>18I',d)
addr=struct.unpack_from('>18I',d,0x48)
size=struct.unpack_from('>18I',d,0x90)
bss,bsz,entry=struct.unpack_from('>3I',d,0xd8)
print('bss',hex(bss),hex(bsz),'entry',hex(entry))
for o,a,s in zip(off,addr,size):
    if s: print(hex(o),hex(a),hex(s))
cs=capstone.Cs(capstone.CS_ARCH_PPC, capstone.CS_MODE_32|capstone.CS_MODE_BIG_ENDIAN)
def dis(a,n):
    o=next(o+a-b for o,b,s in zip(off,addr,size) if b<=a<b+s)
    for i in cs.disasm(d[o:o+n],a):
        print(f'{i.address:08x} {i.mnemonic} {i.op_str}')
dis(0x800041a8,0x90)
