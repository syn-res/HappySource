"""Reproduce bounded v1/v2 coverage comparisons for selected native leads."""
from collections import Counter
import hashlib
import json
from pathlib import Path

import advanced
import resolver

OUT = Path(__file__).resolve().parent / "output/v2"
CASES = [("effect_node_factory", 0x7A9160), ("effect_value_factory", 0x7CFF20),
         ("ui_setup_controller", 0xDBC550), ("effect_consumer_fragment", 0x2AE3E90),
         ("heal_cast_helper_calls", 0x5F4D40)]


def summary(trace):
    counts = Counter(edge["kind"] for edge in trace["edges"])
    table_reads = trace.get("table_reads", [])
    return dict(instructions=trace["instruction_count"], steps=trace["steps"],
                budget_exhausted=trace["budget_exhausted"], pending_paths=trace["pending_paths"],
                edges=dict(counts), stops=dict(Counter(stop["reason"] for stop in trace["stops"])),
                table_read_sites=sorted({row["instruction_rva"] for row in table_reads}),
                annotations=sorted({ins["annotation"] for ins in trace["instructions"] if ins["annotation"]}))


def main():
    image = resolver.Image()
    OUT.mkdir(parents=True, exist_ok=True)
    report = dict(image_sha256=image.sha256,
                  resolver_sha256=hashlib.sha256(Path(resolver.__file__).read_bytes()).hexdigest(),
                  advanced_sha256=hashlib.sha256(Path(advanced.__file__).read_bytes()).hexdigest(),
                  instruction_budget=6000, comparison=[],
                  limitations=["Instruction counts are bounded path coverage, not recovered-function counts.",
                               "Entering a callee can stop a path before a v1 assumed caller continuation; more code is not always visited.",
                               "UI/effect field meanings remain separate behavioral analysis."])
    for name, entry in CASES:
        baseline = resolver.walk(image, entry, limit=6000, cfg=True)
        tables = advanced.walk(image, entry, limit=6000, cfg=True, jump_tables=True)
        calls = advanced.walk(image, entry, limit=6000, cfg=True, jump_tables=True, call_depth=1)
        report["comparison"].append(dict(name=name, entry_rva=entry, baseline=summary(baseline),
                                         tables=summary(tables), tables_and_calls=summary(calls)))
        for label, trace in [("baseline", baseline), ("tables", tables), ("calls", calls)]:
            export = dict(image_sha256=image.sha256, traces=[trace])
            (OUT / f"{name}_{label}.json").write_text(json.dumps(export, indent=2)+"\n", "utf-8")
            (OUT / f"{name}_{label}.asm").write_text(resolver.render(export), "utf-8")
    # Independently assert the two known native dispatch extents from their guards.
    node = advanced.walk(image, 0x7A9160, limit=6000, cfg=True, jump_tables=True)
    node_targets = {edge["target"] for edge in node["edges"] if edge["source"] == 0x7A9187}
    expected = {int.from_bytes(image.read(0x7A936C+4*i,4), "little")-image.base for i in range(17)}
    assert node_targets == expected and len(node_targets) == 17
    value = advanced.walk(image, 0x7CFF20, limit=6000, cfg=True, jump_tables=True)
    value_targets = {edge["target"] for edge in value["edges"] if edge["source"] == 0x7CFF40}
    expected_values = {int.from_bytes(image.read(0x7CFF8C+4*i,4), "little")-image.base for i in range(4)}
    assert value_targets == expected_values and len(value_targets) == 4
    report["native_table_assertions"] = dict(node_factory_cases=17, value_factory_cases=4, passed=True)
    helper = advanced.walk(image, 0x5F4D40, limit=6000, cfg=True, call_depth=1, jump_tables=True)
    returns = {edge["target"] for edge in helper["edges"] if edge["kind"] == "call_return"}
    assert {0x5F4D5C, 0x5F4D6B} <= returns, returns
    report["native_call_assertions"] = dict(return_sites=[hex(x) for x in sorted(returns)], passed=True,
                                             limitation="Some other paths/callees remain unresolved")
    (OUT / "comparison.json").write_text(json.dumps(report, indent=2)+"\n", "utf-8")
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
