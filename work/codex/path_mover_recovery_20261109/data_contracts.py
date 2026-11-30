"""Retain exact source records supporting the mover and gate handoff."""
from hashlib import sha256
import json
from pathlib import Path
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
sys.path.insert(0, str(ROOT))
from bfbr_decode import decode_bfbr, strict_json


def source(relative):
    data = (ROOT / relative).read_bytes()
    payload = decode_bfbr(data, recover_adler=True)
    return dict(path=relative, source_sha256=sha256(data).hexdigest(), payload_sha256=sha256(payload).hexdigest()), \
        json.loads(strict_json(payload))


def main():
    gate_meta, gate = source('Data/json/gimmick/gimmick_castle_gate.json')
    hit_meta, hit = source('Data/json/player/PlayerHitParam.json')
    model_meta, model = source('Data/json/gimmick/GimmickModelParam.json')

    def find(value, key):
        if isinstance(value, dict):
            if key in value:
                return value[key]
            for child in value.values():
                result = find(child, key)
                if result is not None:
                    return result
        return None

    hit_record = find(hit, 'H_Circuit_Damage')
    model_records = {name: find(model, name) for name in ('CastleGate', 'CastleGateWhite', 'CastleGateBlack')}
    assert hit_record is not None and all(value is not None for value in model_records.values())
    report = dict(sources=[gate_meta, hit_meta, model_meta], gate_action=gate,
                  gate_models=model_records, circuit_damage_hit=hit_record)
    target = HERE / 'output/data_contracts.json'
    target.write_text(json.dumps(report, indent=2) + '\n', 'utf-8')
    print('Recorded gate action, gate models and CircuitDamage hit with original input hashes')


if __name__ == '__main__':
    main()
