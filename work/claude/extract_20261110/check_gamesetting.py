"""GameSetting constructor 85BCD0, original x86 (Unicorn, whole image allowed, no stubs needed if it makes no calls;
any call would be reported). Expect frameSync 1, framePerSec (+0x54) 30, boostFrame (+0xA8) 1."""
import struct
import nx
m, image = nx.machine()
cases = []
o = m.owner
m.uc.mem_write(o, b'\xcc' * 0x100)
m.stubs = {}
calls = []
r = m.run(0x85bcd0, ecx=o, allowed=nx.WHOLE)
fs, fps, boost = m.uc.mem_read(o, 1)[0], m.u32(o + 0x54), m.u32(o + 0xa8)
assert (fs, fps, boost) == (1, 30, 1), (fs, fps, boost)
cases.append(dict(name='85BCD0 GameSetting defaults', frameSync=fs, framePerSec=fps, boostFrame=boost,
                  instructions=m.count, returned_this=hex(r)))
nx.save('check_gamesetting', cases, image)
