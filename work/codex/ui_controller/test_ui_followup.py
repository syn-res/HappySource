from __future__ import annotations

import json
from pathlib import Path
import sys
import unittest

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

import followup_analyzer


class UiFollowupTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.image = followup_analyzer.resolver.Image()

    def test_three_way_sticky_title_branch(self):
        self.assertEqual(self.image.read(0xDBC90B, 11), bytes.fromhex("0fb688fd01000085c9743e"))
        self.assertEqual(self.image.read(0xDBC919, 7), bytes.fromhex("83ba9000000000"))
        self.assertEqual(self.image.read(0xDBC961, 10), bytes.fromhex("c78564ffffffb4b53911"))

    def test_set_btn_icon_accepts_eight(self):
        ins = self.image.instruction(0xDBDF75)
        self.assertIsNotNone(ins)
        self.assertEqual((ins.mnemonic, ins.op_str), ("cmp", "dword ptr [ebp + 0xc], 8"))
        branch = self.image.instruction(0xDBDF79)
        self.assertIsNotNone(branch)
        self.assertEqual(branch.mnemonic, "jle")

    def test_scene_equal_path_dispatch_and_out_of_range(self):
        # The equal path reaches the switch at DC0F4B. The unsigned range reject
        # sets f6C=-2 before joining DC126A.
        self.assertEqual(self.image.read(0xDC0F4B, 5), bytes.fromhex("e92d48bd01"))
        self.assertEqual(self.image.read(0xDC125D, 5), bytes.fromhex("e9c785d001"))
        self.assertEqual(followup_analyzer.u32(self.image, 0xDC1468), 0x10DC0F98)

    def test_case_one_movie_names(self):
        self.assertEqual(self.image.read(0x13E9D98, 16).split(b"\0", 1)[0], b"dispKanbanPict")
        self.assertEqual(self.image.read(0x13E6710, 11).split(b"\0", 1)[0], b"closeScene")
        self.assertEqual(self.image.instruction(0x284EF3B).op_str, "1")
        self.assertEqual(self.image.instruction(0x284EF58).op_str, "0x113e9d98")
        self.assertEqual(self.image.instruction(0x2898078).op_str, "0")
        self.assertEqual(self.image.instruction(0x289807A).op_str, "0")
        self.assertEqual(self.image.instruction(0x289808A).op_str, "0x113e6710")

    def test_all_setup_menu_vtables_have_post_targets(self):
        source = json.loads((HERE / "setup_menu_vtables.json").read_text(encoding="utf-8"))
        self.assertEqual(len(source["vtables"]), 22)
        for row in source["vtables"]:
            table = row["vftable_rva"]
            self.assertGreater(followup_analyzer.vtable_length(self.image, table), 36)
            for offset in (0x8C, 0x90):
                target = followup_analyzer.u32(self.image, table + offset) - self.image.base
                self.assertTrue(self.image.executable(target), f"{table:#x}+{offset:#x}")

    def test_descriptor_dispatch_table_and_concrete_overrides(self):
        # Bind the source-built dispatcher to the original bounded jump table and
        # concrete class slots, rather than just testing another Python version.
        expected = (0xDBD014, 0xDBD027, 0xDBD03A, 0xDBD04D, 0xDBD060)
        actual = tuple(followup_analyzer.u32(self.image, 0xDBD08C + i * 4) - self.image.base for i in range(5))
        self.assertEqual(actual, expected)
        source = json.loads((HERE / "setup_menu_vtables.json").read_text(encoding="utf-8"))
        tables = [row["vftable_rva"] for row in source["vtables"] if row["slot"] == 8]
        self.assertEqual(len(tables), 21)
        for table in tables:
            for offset, target in ((0x24, 0xDBCAF0), (0x28, 0xDBCBE0), (0x2C, 0xDBCCF0), (0x30, 0xDBCDE0)):
                self.assertEqual(followup_analyzer.u32(self.image, table + offset) - self.image.base, target)
            login = followup_analyzer.u32(self.image, table + 0x34) - self.image.base
            self.assertEqual(login, 0xD90050 if table == 0x13F27F8 else 0xDBCED0)

    def test_additional_zero_argument_setups_and_state_only_override(self):
        for reference, name_va in ((0xDBCE6E, 0x113E969C), (0xDBCF5E, 0x113F28F8)):
            self.assertEqual(self.image.instruction(reference).op_str, hex(name_va))
            self.assertEqual(self.image.instruction(reference - 8).op_str, "0")
            self.assertEqual(self.image.instruction(reference - 6).op_str, "0")
        self.assertEqual(self.image.read(0xDBCE9D, 7), bytes.fromhex("c7413c04000000"))
        self.assertEqual(self.image.read(0xDBCF8D, 7), bytes.fromhex("c7413c05000000"))
        self.assertEqual(self.image.read(0xD9007B, 7), bytes.fromhex("c7403c05000000"))


if __name__ == "__main__":
    unittest.main(verbosity=2)
