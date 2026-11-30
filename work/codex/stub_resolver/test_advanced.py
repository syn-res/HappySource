"""Guard proofs, hostile table inputs and real call/return contexts."""
from types import SimpleNamespace
import struct
import unittest

import advanced as a
import resolver as r
from test_resolver import Fixture


def u32(value):
    return struct.pack("<I", value)


def call(source, target):
    return b"\xe8" + struct.pack("<i", target - source - 5)


class Image(Fixture):
    def __init__(self, chunks, data=(), writable=()):
        super().__init__(chunks)
        self.data_chunks = set(data)
        self.writable = set(writable)

    def executable(self, address):
        return any(start not in self.data_chunks and start <= address < start + len(data) for start, data in self.chunks.items())

    def section(self, address):
        for start, data in self.chunks.items():
            if start <= address < start + len(data):
                return SimpleNamespace(Characteristics=0x80000000 if start in self.writable else 0x40000000)
        return None


def switch(guard=bytes.fromhex("83f802"), writable=False, bad=False, truncated=False):
    # cmp eax,2; ja default; jmp [eax*4+table]
    code = guard + bytes.fromhex("770bff2485") + u32(Fixture.base + 0x3000)
    targets = [Fixture.base + 0x1100, Fixture.base + 0x1110, Fixture.base + (0xdead if bad else 0x1120)]
    table = b"".join(u32(x) for x in targets[:2 if truncated else 3])
    return Image({0x1000: code, 0x1010: b"\xc3", 0x1100: b"\xc3", 0x1110: b"\xc3", 0x1120: b"\xc3", 0x3000: table},
                 data=[0x3000], writable=[0x3000] if writable else [])


class AdvancedTests(unittest.TestCase):
    def test_guarded_table_recovers_all_cases(self):
        trace = a.walk(switch(), 0x1000, jump_tables=True)
        self.assertEqual({e["target"] for e in trace["edges"] if e["source"] == 0x1005}, {0x1100, 0x1110, 0x1120})
        self.assertEqual(trace["table_reads"][0]["guard_rvas"], [0x1000])

    def test_unguarded_table_stays_unknown(self):
        image = switch(guard=b"\x90\x90\x90")
        trace = a.walk(image, 0x1000, jump_tables=True)
        self.assertFalse(trace["table_reads"])

    def test_writable_table_is_rejected(self):
        trace = a.walk(switch(writable=True), 0x1000, jump_tables=True)
        self.assertFalse(trace["table_reads"])

    def test_disk_iat_is_rejected_even_if_section_is_readonly(self):
        image = switch()
        directories = [SimpleNamespace(VirtualAddress=0, Size=0) for _ in range(13)]
        directories[12] = SimpleNamespace(VirtualAddress=0x3000, Size=12)
        image.pe = SimpleNamespace(OPTIONAL_HEADER=SimpleNamespace(DATA_DIRECTORY=directories))
        self.assertFalse(a.walk(image, 0x1000, jump_tables=True)["table_reads"])

    def test_bad_target_rejects_entire_dispatch(self):
        trace = a.walk(switch(bad=True), 0x1000, jump_tables=True)
        self.assertFalse(any(e["source"] == 0x1005 for e in trace["edges"]))
        self.assertTrue(any(s["reason"] == "invalid_or_external_target_set" for s in trace["stops"]))

    def test_truncated_table_does_not_become_partial_success(self):
        trace = a.walk(switch(truncated=True), 0x1000, jump_tables=True)
        self.assertFalse(trace["table_reads"])

    def test_signed_guard_does_not_imply_nonnegative_index(self):
        image = switch()
        image.chunks[0x1000] = image.chunks[0x1000].replace(b"\x77\x0b", b"\x7f\x0b")
        self.assertFalse(a.walk(image, 0x1000, jump_tables=True)["table_reads"])

    def test_large_guard_is_not_enumerated(self):
        image = switch()
        image.chunks[0x1000] = b"\x3d" + u32(1024) + bytes.fromhex("7709ff2485") + u32(Fixture.base + 0x3000)
        self.assertFalse(a.walk(image, 0x1000, jump_tables=True)["table_reads"])

    def test_clobbered_flags_do_not_reuse_guard(self):
        image = switch()
        image.chunks[0x1000] = bytes.fromhex("83f80285c97709ff2485") + u32(Fixture.base + 0x3000)
        self.assertFalse(a.walk(image, 0x1000, jump_tables=True)["table_reads"])

    def test_two_level_byte_selector_table(self):
        code = bytes.fromhex("83f803772b0fb680") + u32(Fixture.base + 0x3000)
        code += bytes.fromhex("ff2485") + u32(Fixture.base + 0x4000)
        image = Image({0x1000: code, 0x1030: b"\xc3", 0x1100: b"\xc3", 0x1110: b"\xc3", 0x1120: b"\xc3",
                       0x3000: bytes([2, 0, 2, 1]), 0x4000: b"".join(u32(Fixture.base+x) for x in [0x1100, 0x1110, 0x1120])}, data=[0x3000, 0x4000])
        trace = a.walk(image, 0x1000, jump_tables=True)
        self.assertEqual({e["target"] for e in trace["edges"] if e["source"] == 0x100c}, {0x1100, 0x1110, 0x1120})
        self.assertEqual(len(trace["table_reads"]), 2)

    def test_internal_call_returns_constant_for_indirect_jump(self):
        code = call(0x1000, 0x2000) + bytes.fromhex("ffe0")
        image = Image({0x1000: code, 0x2000: b"\xb8"+u32(Fixture.base+0x1100)+b"\xc3", 0x1100: b"\xc3"})
        trace = a.walk(image, 0x1000, call_depth=1)
        self.assertTrue(any(e["kind"] == "call_return" for e in trace["edges"]))
        self.assertTrue(any(e["source"] == 0x1005 and e["target"] == 0x1100 for e in trace["edges"]))

    def test_call_disabled_does_not_guess_result(self):
        image = Image({0x1000: call(0x1000, 0x2000)+bytes.fromhex("ffe0"), 0x2000: b"\xc3"})
        trace = a.walk(image, 0x1000, call_depth=0)
        self.assertTrue(any(e.get("reason") == "depth_limit" for e in trace["edges"]))
        self.assertTrue(any(e["kind"] == "unresolved_indirect_jump" for e in trace["edges"]))

    def test_ret_cleanup_and_leave(self):
        # push target; call helper; jmp eax. Helper returns its argument, ret 4.
        image = Image({0x1000: b"\x68"+u32(Fixture.base+0x1100)+call(0x1005,0x2000)+bytes.fromhex("ffe0"),
                       0x2000: bytes.fromhex("558bec8b4508c9c20400"), 0x1100:b"\xc3"})
        trace = a.walk(image, 0x1000, call_depth=1)
        self.assertTrue(any(e["kind"] == "call_return" and e["cleanup_bytes"] == 4 for e in trace["edges"]))
        self.assertTrue(any(e["target"] == 0x1100 for e in trace["edges"]))

    def test_same_callee_two_return_sites_remain_distinct(self):
        image = Image({0x1000: call(0x1000,0x2000)+call(0x1005,0x2000)+b"\xc3", 0x2000:b"\xc3"})
        trace = a.walk(image,0x1000,call_depth=1)
        self.assertEqual({e["target"] for e in trace["edges"] if e["kind"] == "call_return"}, {0x1005,0x100a})

    def test_recursive_calls_obey_depth_budget(self):
        image = Image({0x1000: call(0x1000,0x1000)+b"\xc3"})
        trace = a.walk(image,0x1000,call_depth=2)
        self.assertEqual(sum(e["kind"] == "call_entered" for e in trace["edges"]),2)
        self.assertTrue(any(e.get("reason") == "depth_limit" for e in trace["edges"]))

    def test_unknown_call_invalidates_preserved_return_frame(self):
        image = Image({0x1000:call(0x1000,0x2000)+b"\xc3",0x2000:bytes.fromhex("ffd0c3")})
        trace=a.walk(image,0x1000,call_depth=2)
        self.assertFalse(any(e["kind"]=="call_return" for e in trace["edges"]))
        self.assertTrue(any(s["reason"]=="unresolved_call_return" for s in trace["stops"]))


if __name__ == "__main__":
    unittest.main(verbosity=2)
