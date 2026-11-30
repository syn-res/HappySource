"""Regression checks for the recovered binary/data boundary."""
import json
from pathlib import Path
import tempfile
import unittest
import recover
from extract_contract import extract

class ContractTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.image=recover.resolver.Image()
        cls.rows=extract(cls.image)
        cls.by_name={r['name']:r for r in cls.rows}
        cls.contract=json.loads((recover.HERE/'output/contract.json').read_text('utf-8'))
    def test_wrong_image_rejected_before_disassembly(self):
        with tempfile.TemporaryDirectory(dir=recover.HERE) as directory:
            path=Path(directory)/'wrong.pe'
            path.write_bytes(b'Not the canonical reference image')
            with self.assertRaisesRegex(ValueError,'Not the canonical'):
                recover.resolver.Image(path)
    def test_complete_field_and_index_mapping(self):
        self.assertEqual(len(self.rows),45)
        self.assertEqual({r['display_index'] for r in self.rows},set(range(45)))
        self.assertEqual(self.by_name['specialAttack']['display_index'],37)
        self.assertEqual(self.by_name['move_left']['display_index'],34)
        self.assertEqual(self.by_name['move_back']['display_index'],35)
        self.assertEqual(self.by_name['teamskill_Join']['display_index'],44)
    def test_missing_fields_come_from_constructor(self):
        want={'camUp':1792,'camDown':1793,'skillChange_mouse':32,
              'wheelKeyCam':16,'skillUse_Key':32,'teamskill_Join':84}
        for name,value in want.items():self.assertEqual(self.by_name[name]['value'],value)
        self.assertNotIn('camTurn',self.by_name)
        self.assertEqual(self.by_name['move']['value'],0)
    def test_table_overlay_is_distinct_from_compiled_defaults(self):
        by_name={r['name']:r for r in self.contract['fields']}
        self.assertEqual(self.contract['source_encoding'],'cp932')
        self.assertFalse(self.contract['adler_recovered'])
        self.assertEqual((by_name['control_mode']['value'],by_name['control_mode']['without_launcher']),(0,1))
        self.assertEqual((by_name['skillA']['value'],by_name['skillA']['without_launcher']),(67,49))
        self.assertEqual(self.contract['table_unregistered_fields'],{'skillChange_Revers':False})
        launcher=self.contract['launcher']
        self.assertEqual(len(launcher['key_fields']),40)
        self.assertEqual(len(launcher['overrides']),42)
        mapping={r['target']:r['source'] for r in launcher['overrides']}
        self.assertEqual(mapping['camUp'],'KeyConf.CameraZoomIn')
        self.assertEqual(mapping['skillChange_mouse'],'KeyConf.SkillChangeMouse')
        self.assertEqual(mapping['teamskill_Join'],'KeyConf.TeamSkillJoin')
        self.assertEqual(mapping['control_mode'],'ControlMode')
        self.assertNotIn('wheelKeyCam',mapping)
        self.assertNotIn('skillUse_Key',mapping)
        codes=self.contract['key_name_codes']
        self.assertEqual(len(codes),106)
        self.assertEqual(codes[5],{'index':5,'code':1792})
        self.assertEqual(codes[6],{'index':6,'code':1793})

if __name__=='__main__':unittest.main(verbosity=2)
