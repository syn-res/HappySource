"""Raft reset 5D4660 and leg advance 5D49D0, original x86, for start legs outside the two-leg contract (sligP / sligQ
ship param8_ 3 and 4). Stubs: E5C250 (path-file lookup, returns 1) and 5D4AE0 (bind numbered path; recorded)."""
import nx
m, image = nx.machine()
cases = []
o = m.record
for family in (0, 1):
    for start in (0, 1, 2, 3, 4, 6):
        m.uc.mem_write(o, b'\0' * 0x200)
        m.put(o + 0xf8, family); m.put(o + 0xfc, start); m.put(o + 0x100, 0)
        binds, files = [], []
        m.stubs = {0xe5c250: lambda x: (files.append(nx.fixture.Machine.s(x, x.arg(0))), x.ret(1, 4))[1],
                   0x5d4ae0: lambda x: (binds.append(x.u32(o + 0x104)), x.ret(0))[1]}
        m.run(0x5d4660, ecx=o, allowed=[(0x5d4660, 0x5d4742)])
        row = dict(name='raft reset + 4 advances', family=family, param8=start, file=files[0],
                   reset=dict(path=m.u32(o + 0x104), leg_index=m.u32(o + 0x108), bound=list(binds)), advances=[])
        assert files == ['gligA_raftpath.gpt' if family == 0 else 'gligB_raftpath.gpt']
        assert binds == ([start] if start in (1, 2) else []), (start, binds)
        seq = []
        for _ in range(4):
            del binds[:]
            m.run(0x5d49d0, ecx=o, allowed=[(0x5d49d0, 0x5d4ad4)])
            seq.append(m.u32(o + 0x104))
            row['advances'].append(dict(path=m.u32(o + 0x104), leg_index=m.u32(o + 0x108), bound=list(binds),
                                        facing_flag=m.u32(o + 0x100)))
        want = {1: [2, 1, 2, 1], 2: [1, 2, 1, 2]}.get(start, [start] * 4)   # outside 1..2 the id never changes
        assert seq == want, (start, seq)
        assert [a['leg_index'] for a in row['advances']] == [(p - 1) & 0xffffffff for p in want]
        cases.append(row)
nx.save('check_raft_legs', cases, image)
