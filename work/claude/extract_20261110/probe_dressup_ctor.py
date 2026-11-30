"""Run constructor 9FA000 (0x3538-byte object, allocated at 9F060F) in Unicorn. Stubs: F07A60 allocator (bump
allocator in a scratch region); any unmapped access fails the run. Reports the vtables stored at +0x1200 / +0x31DC."""
import struct
import nx
from unicorn import UC_HOOK_MEM_UNMAPPED, x86_const as ux
m, image = nx.machine()
heap = [0x60000000]
m.uc.mem_map(0x60000000, 0x01000000)
def alloc(x):
    size = x.arg(0); p = heap[0]; heap[0] += (size + 15) & ~15
    x.uc.mem_write(p, b'\0' * min(size, 0x10000)); x.ret(p)
m.stubs = {0xf07a60: alloc}
obj = 0x61000000 - 0x10000
m.uc.mem_write(obj, b'\0' * 0x3538)
bad = []
m.uc.hook_add(UC_HOOK_MEM_UNMAPPED, lambda uc, a, addr, size, v, u: (bad.append(hex(addr)), False)[1])
m.count = 0
try:
    m.allowed = nx.WHOLE; m.stops = set(); m.count = 0; m.ended = None
    m.put(0, 0); m.put(m.stack, m.stop)
    m.uc.reg_write(ux.UC_X86_REG_ESP, m.stack); m.uc.reg_write(ux.UC_X86_REG_EBP, 0); m.uc.reg_write(ux.UC_X86_REG_ECX, obj)
    m.uc.emu_start(image.base + 0x9fa000, 0, count=20_000_000)
    print('ended', m.ended, 'after', m.count, 'instructions')
except Exception as e:
    print('stopped:', e, 'count', m.count, 'eip', hex(m.uc.reg_read(ux.UC_X86_REG_EIP) - 0x10000000), bad[:3])
for off in (0, 0x1200, 0x31dc, 0x2250, 0x313c):
    v = m.u32(obj + off)
    vt = m.u32(v) - 0x10000000 if 0x60000000 <= v < 0x61000000 or 0x10000000 <= v < 0x14000000 else None
    print(hex(off), hex(v), 'vtable of pointee' if vt else '', hex(vt) if vt else '', '| own value is image ptr' if 0x10000000 <= v < 0x14000000 else '')
import collections
vts = []
for off in range(0, 0x3538, 4):
    v = m.u32(obj + off)
    if 0x11387000 <= v < 0x115ef000:   # .rdata
        vts.append((off, v - 0x10000000))
print(len(vts), 'rdata pointers in the object:', [(hex(o), hex(v)) for o, v in vts[:30]])
