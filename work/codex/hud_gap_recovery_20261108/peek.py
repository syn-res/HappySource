"""Inspect raw section bytes, including candidate non-executable continuations."""
import argparse
import recover

parser = argparse.ArgumentParser()
parser.add_argument('spans', nargs='+')
args = parser.parse_args()
image = recover.resolver.Image()
for span in args.spans:
    start, size = (int(value, 0) for value in span.split(':'))
    section = image.section(start)
    if section is None:
        print(f'{start:#x} has no raw bytes')
        continue
    name = section.Name.rstrip(b'\0').decode('ascii')
    print(f'{start:#x} {name} executable={image.executable(start)}')
    for ins in image.md.disasm(image.read(start, size), image.base + start):
        print(f'{ins.address-image.base:08x} {ins.bytes.hex():24} {ins.mnemonic:8} {ins.op_str}')
