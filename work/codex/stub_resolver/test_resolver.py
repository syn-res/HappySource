"""Regression cases for proof boundaries and differential x86 patch validation."""
from pathlib import Path
import random
import struct
import sys
import unittest

import resolver as r


class Fixture:
    base = 0x10000000
    def __init__(self, chunks):
        self.chunks = chunks
        self.md = r.cs.Cs(r.cs.CS_ARCH_X86, r.cs.CS_MODE_32)
        self.md.detail = True

    def read(self, address, count):
        for start, data in self.chunks.items():
            if start <= address and address + count <= start + len(data):
                return data[address-start:address-start+count]
        raise ValueError("unmapped fixture")

    def executable(self, address):
        return any(start <= address < start + len(data) for start, data in self.chunks.items())

    def protector(self, address):
        return address >= 0x2000

    def offset(self, address):
        raise ValueError("Fixtures have no optional string annotation table")

    def instruction(self, address):
        for start, data in self.chunks.items():
            if start <= address < start + len(data):
                return next(self.md.disasm(data[address-start:], self.base + address, count=1), None)
        return None


def transfer(va):
    return b"\x68" + struct.pack("<I", va) + bytes.fromhex("8d642404ff6424fc")


def stop_reasons(trace):
    return {x["reason"] for x in trace["stops"]}


class ResolverTests(unittest.TestCase):
    def test_direct_chain_preserves_real_instruction(self):
        image = Fixture({0x1000: bytes.fromhex("e9fb0f0000"), 0x2000: bytes.fromhex("894dfce900f0ffff"), 0x1008: b"\xc3"})
        trace = r.walk(image, 0x1000)
        self.assertEqual([i["rva"] for i in trace["instructions"]], [0x1000, 0x2000, 0x2003, 0x1008])
        self.assertIn("mov", [i["mnemonic"] for i in trace["instructions"]])

    def test_stack_jump_and_patch_shape(self):
        image = Fixture({0x2000: transfer(Fixture.base + 0x1000), 0x1000: b"\xc3"})
        trace = r.walk(image, 0x2000)
        self.assertEqual(trace["edges"][0]["target"], 0x1000)
        self.assertEqual(trace["edges"][0]["kind"], "resolved_indirect_jump")
        patch = r.stack_jump_patch(image, 0x2000)
        self.assertEqual(len(bytes.fromhex(patch["replacement"])), 13)

    def test_stack_return(self):
        image = Fixture({0x2000: b"\x68" + struct.pack("<I", Fixture.base + 0x1000) + b"\xc3", 0x1000: b"\xc3"})
        trace = r.walk(image, 0x2000)
        self.assertEqual(trace["edges"][0]["kind"], "resolved_stack_return")
        self.assertEqual(trace["edges"][0]["target"], 0x1000)

    def test_register_jump(self):
        image = Fixture({0x2000: b"\xb8" + struct.pack("<I", Fixture.base + 0x1000) + b"\xff\xe0", 0x1000: b"\xc3"})
        self.assertEqual(r.walk(image, 0x2000)["edges"][0]["target"], 0x1000)

    def test_conditional_return_forks(self):
        code = b"\xb8" + struct.pack("<I", Fixture.base + 0x1000)
        code += b"\xb9" + struct.pack("<I", Fixture.base + 0x1010)
        code += bytes.fromhex("0f45c150c3")  # cmovne eax,ecx; push eax; ret
        image = Fixture({0x2000: code, 0x1000: b"\xc3", 0x1010: b"\xc3"})
        trace = r.walk(image, 0x2000, cfg=True)
        self.assertEqual({e["target"] for e in trace["edges"]}, {0x1000, 0x1010})
        self.assertTrue({0x1000, 0x1010} <= {i["rva"] for i in trace["instructions"]})

    def test_conditional_branch_modes(self):
        image = Fixture({0x2000: bytes.fromhex("7401c3c3")})
        self.assertEqual(len(r.walk(image, 0x2000)["instructions"]), 1)
        self.assertEqual(len(r.walk(image, 0x2000, cfg=True)["instructions"]), 3)

    def test_unknown_jump_stays_unknown(self):
        trace = r.walk(Fixture({0x2000: bytes.fromhex("ff6424fc")}), 0x2000)
        self.assertEqual(trace["edges"][0]["kind"], "unresolved_indirect_jump")

    def test_partial_register_write_invalidates(self):
        code = b"\xb8" + struct.pack("<I", Fixture.base + 0x1000) + bytes.fromhex("b001ffe0")
        trace = r.walk(Fixture({0x2000: code, 0x1000: b"\xc3"}), 0x2000)
        self.assertIsNone(trace["edges"][0]["target"])

    def test_partial_cmov_write_invalidates_parent_register(self):
        code = b"\xb8" + struct.pack("<I", Fixture.base + 0x1000) + bytes.fromhex("660f45c1ffe0")
        trace = r.walk(Fixture({0x2000: code, 0x1000: b"\xc3"}), 0x2000)
        self.assertIsNone(trace["edges"][0]["target"])

    def test_partial_stack_write_invalidates(self):
        code = b"\x68" + struct.pack("<I", Fixture.base + 0x1000) + bytes.fromhex("c6042401c3")
        trace = r.walk(Fixture({0x2000: code, 0x1000: b"\xc3"}), 0x2000)
        self.assertFalse(trace["edges"])

    def test_unknown_store_may_alias_stack(self):
        code = b"\x68" + struct.pack("<I", Fixture.base + 0x1000) + bytes.fromhex("8901c3")
        trace = r.walk(Fixture({0x2000: code, 0x1000: b"\xc3"}), 0x2000)
        self.assertFalse(trace["edges"])

    def test_calls_forget_register_constants(self):
        code = b"\xb8" + struct.pack("<I", Fixture.base + 0x1000) + bytes.fromhex("ffd0ffe0")
        trace = r.walk(Fixture({0x2000: code, 0x1000: b"\xc3"}), 0x2000)
        self.assertEqual(trace["edges"][0]["kind"], "call_not_entered")
        self.assertIsNone(trace["edges"][1]["target"])

    def test_add_sub_stack_tracking(self):
        code = bytes.fromhex("83ec20") + transfer(Fixture.base + 0x1000)
        trace = r.walk(Fixture({0x2000: code, 0x1000: b"\xc3"}), 0x2000)
        self.assertEqual(trace["edges"][0]["target"], 0x1000)

    def test_budget_is_reported(self):
        trace = r.walk(Fixture({0x2000: b"\x90"*10}), 0x2000, limit=3)
        self.assertTrue(trace["budget_exhausted"])

    def test_cycle_is_reported(self):
        trace = r.walk(Fixture({0x2000: bytes.fromhex("ebfe")}), 0x2000)
        self.assertIn("visited_state", stop_reasons(trace))

    def test_loop_reports_two_edges(self):
        trace = r.walk(Fixture({0x2000: bytes.fromhex("e2fec3")}), 0x2000)
        self.assertEqual({e["kind"] for e in trace["edges"]}, {"conditional_taken", "conditional_fallthrough"})

    def test_far_return_not_treated_as_near_thunk(self):
        image = Fixture({0x2000: b"\x68" + struct.pack("<I", Fixture.base + 0x1000) + b"\xcb", 0x1000: b"\xc3"})
        trace = r.walk(image, 0x2000)
        self.assertIn("unsupported_far_return", stop_reasons(trace))
        self.assertFalse(trace["edges"])

    def test_non_executable_target_is_not_entered(self):
        trace = r.walk(Fixture({0x2000: transfer(Fixture.base + 0x1000)}), 0x2000)
        self.assertIn("unknown_or_external_jump", stop_reasons(trace))

    def test_patch_rejects_interior_target(self):
        image = Fixture({0x2000: transfer(Fixture.base + 0x2005)})
        self.assertIsNone(r.stack_jump_patch(image, 0x2000))

    def test_decrement_store_esp_is_not_push_esp(self):
        image = Fixture({0x2000: bytes.fromhex("8d6424fc89242490")})
        self.assertIsNone(r.patch_candidate(image, 0x2000))

    def test_differential_all_push_variants(self):
        sys.path.insert(0, str(r.ROOT / "work/codex/unpack/static/deps"))
        from unicorn import Uc, UC_ARCH_X86, UC_MODE_32
        from unicorn import x86_const as ux
        regs = [ux.UC_X86_REG_EAX, ux.UC_X86_REG_EBX, ux.UC_X86_REG_ECX,
                ux.UC_X86_REG_EDX, ux.UC_X86_REG_ESI, ux.UC_X86_REG_EDI,
                ux.UC_X86_REG_EBP, ux.UC_X86_REG_ESP, ux.UC_X86_REG_EFLAGS]
        rng = random.Random(171)
        patterns = []
        for reg in range(8):
            patterns.append(bytes([0x89, 0x44 | (reg << 3), 0x24, 0xfc]) + bytes.fromhex("8d6424fc"))
            if reg != 4:
                patterns.append(bytes.fromhex("8d6424fc") + bytes([0x89, 0x04 | (reg << 3), 0x24]))
        for original in patterns:
            image = Fixture({0x2000: original + b"\x90" * 16})
            patch = r.patch_candidate(image, 0x2000)
            self.assertIsNotNone(patch, original.hex())
            for case in range(64):
                initial = [rng.getrandbits(32) for _ in range(7)] + [0x50000800, 2 | (rng.getrandbits(12) & 0xcd5)]
                memory = rng.randbytes(0x1000)
                results = []
                for code in (original, bytes.fromhex(patch["replacement"])):
                    uc = Uc(UC_ARCH_X86, UC_MODE_32)
                    uc.mem_map(image.base, 0x4000)
                    uc.mem_map(0x50000000, 0x1000)
                    uc.mem_write(0x50000000, memory)
                    uc.mem_write(image.base + 0x2000, code)
                    for reg, value in zip(regs, initial):
                        uc.reg_write(reg, value)
                    uc.emu_start(image.base + 0x2000, image.base + 0x2000 + len(code), count=12)
                    self.assertEqual(uc.reg_read(ux.UC_X86_REG_EIP), image.base + 0x2000 + len(code))
                    results.append(([uc.reg_read(reg) for reg in regs], bytes(uc.mem_read(0x50000000, 0x1000))))
                self.assertEqual(results[0], results[1], (original.hex(), case))

    def test_differential_patch_execution(self):
        # Compare every GPR, EFLAGS, ESP and the entire stack page after ORIGINAL
        # vs REPLACEMENT x86 executes to the same target. No game code is executed.
        sys.path.insert(0, str(r.ROOT / "work/codex/unpack/static/deps"))
        from unicorn import Uc, UC_ARCH_X86, UC_MODE_32
        from unicorn import x86_const as ux
        image = Fixture({0x2000: transfer(Fixture.base + 0x1000), 0x1000: b"\xc3"})
        patch = r.stack_jump_patch(image, 0x2000)
        regs = [ux.UC_X86_REG_EAX, ux.UC_X86_REG_EBX, ux.UC_X86_REG_ECX,
                ux.UC_X86_REG_EDX, ux.UC_X86_REG_ESI, ux.UC_X86_REG_EDI,
                ux.UC_X86_REG_EBP, ux.UC_X86_REG_ESP, ux.UC_X86_REG_EFLAGS]
        rng = random.Random(170)
        for case in range(64):
            initial = [rng.getrandbits(32) for _ in range(7)] + [0x50000800, 2 | (rng.getrandbits(12) & 0xcd5)]
            memory = rng.randbytes(0x1000)
            results = []
            for code in (bytes.fromhex(patch["original"]), bytes.fromhex(patch["replacement"])):
                uc = Uc(UC_ARCH_X86, UC_MODE_32)
                uc.mem_map(image.base, 0x4000)
                uc.mem_map(0x50000000, 0x1000)
                uc.mem_write(0x50000000, memory)
                uc.mem_write(image.base + 0x2000, code)
                for reg, value in zip(regs, initial):
                    uc.reg_write(reg, value)
                uc.emu_start(image.base + 0x2000, image.base + 0x1000, count=10)
                self.assertEqual(uc.reg_read(ux.UC_X86_REG_EIP), image.base + 0x1000)
                results.append(([uc.reg_read(reg) for reg in regs], bytes(uc.mem_read(0x50000000, 0x1000))))
            self.assertEqual(results[0], results[1], case)


if __name__ == "__main__":
    unittest.main(verbosity=2)
