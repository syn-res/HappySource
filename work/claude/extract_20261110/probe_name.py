import nx
m, image = nx.machine()
src, res = m.record, m.owner
for name in ('sligB_Dhit.ccp', 'sligB_Chit_fort.ccp', 'ABCxyz_09.CCP'):
    nx.cstr(m, src, name); m.uc.mem_write(res, b'\xcc' * 0x100)
    try:
        r = m.run(0xb72870, args=[src], ecx=res, allowed=nx.WHOLE)
        print(name, '->', bytes(m.uc.mem_read(res + 0x10, 0x40)).split(b'\0')[0], m.count)
    except Exception as e:
        print('ERR', e, hex(m.uc.reg_read(nx.fixture.ux.UC_X86_REG_EIP)))
