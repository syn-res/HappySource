"""Native-image evidence checks, independent of a replacement UI implementation."""
import struct
import unittest

import extract_contract as contract
import recover


class DressupEvidence(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.image = recover.resolver.Image()
        cls.report = contract.extract(cls.image)

    def test_callback_tables_and_targets(self):
        tables = self.report["callbacks"]
        self.assertEqual({k: len(v) for k, v in tables.items()},
                         {"custom": 18, "custom_job": 3, "inventory": 25})
        expected = {"inventory": {"_root.getTabInfo": 0xCB8CE0, "_root.equipItem": 0xCB9BB0,
                                   "_root.save": 0xCBA760, "_root.isEquipItem": 0xCB9A10},
                    "custom": {"_root.configUI": 0xC51700, "_root.onPushItemEquipSetSlot": 0xC51A20},
                    "custom_job": {"_root.getSetNo": 0xC51DD0, "_root.emphasisJob": 0xC52660}}
        for key, entries in tables.items():
            actual = {row["path"]: int(row["target_rva"], 0) for row in entries}
            self.assertEqual(len(actual), len(entries))
            for name, target in expected[key].items():
                self.assertEqual(actual[name], target)
            for row in entries:
                ins = self.image.instruction(int(row["name_store_rva"], 0))
                target = self.image.instruction(int(row["target_store_rva"], 0))
                self.assertEqual(ins.operands[0].mem.disp + 4, target.operands[0].mem.disp)

    def test_slot_order_and_row_geometry(self):
        self.assertEqual([row["name"] for row in self.report["tab_names"]],
                         ["head", "body", "rightHand", "leftHand", "accessory"])
        self.assertEqual(self.report["minimum_rows"], 5)
        self.assertEqual(self.image.instruction(0xCBD69D).op_str, "ecx, 5")
        self.assertEqual(self.image.instruction(0xCBD6C6).op_str, "edx, dword ptr [0x113eb41c]")
        self.assertEqual(self.image.instruction(0xCBD755).op_str, "5")
        self.assertEqual(self.image.instruction(0xCBD77E).op_str, "dword ptr [ebp - 0x58], 5")

    def test_native_item_properties(self):
        # Exact field references in the native writer, rather than a second
        # Python implementation of the replacement host's object builder.
        for rva, name in ((0xCB190B, "isNew"), (0xCB19D4, "rare"), (0xCB1A6A, "value"),
                          (0xCB1B13, "reserve"), (0xCB1BFA, "equip"),
                          (0xCB1C99, "profileIndex"), (0xCB1D77, "set"), (0xCB1E64, "partIndex")):
            ins = self.image.instruction(rva)
            self.assertEqual(ins.mnemonic, "push")
            self.assertEqual(contract.cstring(self.image, ins.operands[0].imm - self.image.base), name)
        self.assertEqual(self.image.instruction(0xCB1AD0).op_str, "0x10f2e020")
        self.assertEqual(self.image.instruction(0xCB1F12).op_str, "dword ptr [ebp - 0xa0], 0")

    def test_save_completion_event(self):
        self.assertEqual(self.report["save_completed"]["argument"], "completeSaved")
        self.assertEqual(self.report["save_completed"]["format"], "%s")
        self.assertEqual(self.image.instruction(0xCBC02E).op_str, "0x113e74cc")
        self.assertEqual(self.image.instruction(0xCBC03A).op_str, "0x113e74ac")
        self.assertEqual(contract.cstring(self.image, 0x13E74AC), "_global.machine.processEvent")

    def test_platform_and_stats_types(self):
        self.assertEqual(self.image.read(0xE301DC, 10), bytes.fromhex("c78538ffffff04000000"))
        self.assertEqual(contract.cstring(self.image, 0x13F61D0), "WINDOWS")
        # Eight contiguous original GFxValue initializations, 0x10 bytes apart.
        type_stores = (0xD2AD61, 0xD2AD85, 0xD2ADAE, 0xD2ADD7,
                       0xD2AE00, 0xD2AE3E, 0xD2AEA4, 0xD2AED0)
        self.assertEqual([self.image.instruction(rva).operands[1].imm for rva in type_stores],
                         [5, 3, 3, 3, 3, 2, 3, 2])
        self.assertEqual(self.image.instruction(0xD2AF3E).op_str, "8")

    def test_bounded_category_lookup(self):
        self.assertEqual(self.image.instruction(0x2EDD570).op_str, "eax, eax, 0x14")
        self.assertEqual(self.image.instruction(0x2EDD573).op_str, "eax, 0x113f4858")
        self.assertEqual(self.image.instruction(0xC4AF5F).op_str, "eax, dword ptr [edx + ecx*4]")
        self.assertEqual(len(self.report["category_rows"]), 6)
        for n, row in enumerate(self.report["category_rows"]):
            self.assertEqual(row["values"], list(struct.unpack("<5i", self.image.read(0x13F4858 + n * 20, 20))))


if __name__ == "__main__":
    unittest.main(verbosity=2)
