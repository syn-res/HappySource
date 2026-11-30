from __future__ import annotations

import unittest
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))

import ui_vtables
import ui_xrefs


class UiControllerToolTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.image = ui_xrefs.resolver.Image()

    def xrefs(self, name: str) -> list[int]:
        locations = ui_xrefs.string_locations(self.image, name)
        self.assertEqual(len(locations), 1, name)
        return [row["rva"] for row in ui_xrefs.confirmed_xrefs(self.image, locations[0])]

    def test_primary_controller_xrefs(self):
        expected = {
            "SceneModeState": [0x29A81FC],
            "setupMenu": [0xDBC8CA],
            "setupTitle": [0xDBCB7E],
            "setupStageSelect": [0xDBCC6E],
            "setupTagSelect": [0xDBCD7E],
            "setBtnString": [0xDBDC2F],
            "setBtnIcon": [0xDBE018],
            "setListInfo": [0xDBE239],
            "setKeyHelpString": [0xDBE37B, 0xE199FF],
            "setHelpString": [0xDBE54B],
            "setNoticeString": [0xDBEAF4],
            "setNoticePictNum": [0xDBEC28],
            "setNewsScrollSpeed": [0xDBED47],
        }
        for name, xrefs in expected.items():
            with self.subTest(name=name):
                self.assertEqual(self.xrefs(name), xrefs)

    def test_xrefs_are_operand_confirmed(self):
        location = ui_xrefs.string_locations(self.image, "setupMenu")[0]
        row = ui_xrefs.confirmed_xrefs(self.image, location)[0]
        self.assertEqual(row["instruction"], "push 0x113f3ed8")
        self.assertFalse(row["protector_section"])

    def test_setup_menu_shared_vtable_slot(self):
        locations = ui_vtables.pointer_locations(self.image, 0xDBC550)
        rows = []
        for location in locations:
            section = self.image.section(location)
            if not section or section.Characteristics & 0x20000000:
                continue
            table = ui_vtables.find_table_start(self.image, location)
            if table is not None:
                rows.append((location, table, (location - table) // 4))
        self.assertEqual(len(rows), 22)
        self.assertEqual([slot for _, _, slot in rows], [8] * 21 + [10])
        self.assertTrue(all(not self.image.section(location).Characteristics & 0x80000000 for location, _, _ in rows))

    def test_scene_mode_switch_table(self):
        table = [ui_vtables.u32(self.image, 0xDC1468 + 4 * index) for index in range(5)]
        self.assertEqual(
            table,
            [0x10DC0F98, 0x10DC1258, 0x10DC118E, 0x10DC1258, 0x10DC118E],
        )

    def test_scene_mode_sentinel(self):
        raw = self.image.read(0x13F4010, 8)
        self.assertEqual(raw, bytes.fromhex("0000000000409f40"))


if __name__ == "__main__":
    unittest.main(verbosity=2)
