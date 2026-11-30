"""Stage collision signature selection, original x86 7469C0 (suffix tests through 110954F0)."""
import nx
m, image = nx.machine()
cases = []
A, B = m.record, m.record + 0x400
# 1. 110954F0 alone (leaf; whole image allowed, no stubs): strstr semantics, case-sensitive
for hay, needle, want in (('sligB_Dhit', '_dhit', None), ('sligb_dhit', '_dhit', 5), ('sligB_dhit.ccp', '_dhit', 5),
                          ('_ehit', '_ehit', 0), ('abc', '_fort', None), ('sdesA_fort_02', '_fort', 5), ('x_mhit', '_mhit', 1)):
    nx.cstr(m, A, hay); nx.cstr(m, B, needle)
    r = m.run(0x10954f0, args=[A, B], allowed=nx.WHOLE)
    got = None if r == 0 else r - A
    assert got == want, (hay, needle, got, want)
    cases.append(dict(name='110954F0 substring search', haystack=hay, needle=needle, result_offset=got, instructions=m.count))
# 2. 7469C0 complete: resource fixture (+0x80 loaded flag, +0x78 data pointer, +0x10 name); 2EFA50 (world getter) and
#    33DD30 (register) are recording stubs.
for name, want in (('sligb_chit', 0x600), ('sligb_dhit', 0x20000000), ('sligb_ehit', 0x40000000), ('sligb_mhit', 0x8000),
                   ('sligb_fort', 0x2200), ('sligB_Dhit', 0x600), ('x_ehit_dhit', 0x40000000), ('navi', 0x600)):
    res = m.owner
    m.uc.mem_write(res, b'\0' * 0x100)
    m.byte(res + 0x80, 1); m.put(res + 0x78, 0xC0FFEE00); nx.cstr(m, res + 0x10, name)
    seen = []
    m.stubs = {0x2efa50: lambda x: x.ret(0x77770000),
               0x33dd30: lambda x: (seen.append((x.ecx(), x.arg(0), x.arg(1))), x.ret(1, 8))[1]}
    r = m.run(0x7469c0, args=[res], allowed=nx.WHOLE)
    assert seen == [(0x77770000, 0xC0FFEE00, want)], (name, seen)
    assert r & 0xff == 1
    cases.append(dict(name='7469C0 signature by resource name', resource_name=name, signature=hex(want)))
m.uc.mem_write(m.owner, b'\0' * 0x100)
seen = []
r = m.run(0x7469c0, args=[m.owner], allowed=nx.WHOLE)
assert r & 0xff == 0 and not seen
cases.append(dict(name='7469C0 unloaded resource registers nothing'))
# 3. Full chain on the shipped member names: original name setter B72870 (lower-cases, 0x40 limit) then 7469C0.
for member, want in (('sligB_Chit.ccp', 0x600), ('sligB_Chit_fort.ccp', 0x2200), ('sligB_Dhit.ccp', 0x20000000),
                     ('sligB_Ehit.ccp', 0x40000000), ('sligB_test_map_Chit_fort.ccp', 0x2200), ('navi.ccp', 0x600)):
    res = m.owner
    m.uc.mem_write(res, b'\0' * 0x100)
    nx.cstr(m, m.record, member)
    m.stubs = {}
    m.run(0xb72870, args=[m.record], ecx=res, allowed=nx.WHOLE)
    stored = bytes(m.uc.mem_read(res + 0x10, 0x40)).split(b'\0')[0].decode()
    assert stored == member.lower(), stored
    m.byte(res + 0x80, 1); m.put(res + 0x78, 0xC0FFEE00)
    seen = []
    m.stubs = {0x2efa50: lambda x: x.ret(0x77770000),
               0x33dd30: lambda x: (seen.append(x.arg(1)), x.ret(1, 8))[1]}
    m.run(0x7469c0, args=[res], allowed=nx.WHOLE)
    assert seen == [want], (member, seen)
    cases.append(dict(name='B72870 name setter + 7469C0', member=member, stored_name=stored, signature=hex(want)))
nx.save('check_sign', cases, image)
