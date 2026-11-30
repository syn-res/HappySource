"""Count 4-byte values in an image that point into the image at its preferred base but are NOT covered by a base
relocation entry (so the loader leaves them unchanged when the image is loaded at another base).
  python -I unreloc_scan.py <pe> [--aligned]
Reports per section: total in-image pointer-like dwords, relocated, unrelocated; and sample RVAs."""
import sys, struct, collections
sys.path.insert(0, r'C:/Users/Perfectsyn/Downloads/Happy Wars/work/codex/unpack/deps')
import pefile
path = sys.argv[1]; aligned = '--aligned' in sys.argv
pe = pefile.PE(path, fast_load=True); pe.parse_data_directories(directories=[pefile.DIRECTORY_ENTRY['IMAGE_DIRECTORY_ENTRY_BASERELOC']])
base = pe.OPTIONAL_HEADER.ImageBase; size = pe.OPTIONAL_HEADER.SizeOfImage
rel = set()
for blk in getattr(pe, 'DIRECTORY_ENTRY_BASERELOC', []):
    for e in blk.entries:
        if e.type == 3: rel.add(e.rva)
print(f'image base {base:#x} size {size:#x} HIGHLOW relocations {len(rel)}')
stats = collections.OrderedDict(); samples = collections.defaultdict(list)
for s in pe.sections:
    name = s.Name.rstrip(b'\0').decode(); va = s.VirtualAddress; data = s.get_data()[:s.Misc_VirtualSize]
    tot = r = u = 0
    step = 4 if aligned else 1
    for off in range(0, len(data) - 3, step):
        v = struct.unpack_from('<I', data, off)[0]
        if base <= v < base + size:
            tot += 1
            if va + off in rel: r += 1
            else:
                u += 1
                if len(samples[name]) < 8: samples[name].append(f'{va + off:#x}->{v - base:#x}')
    stats[name] = (tot, r, u)
for n, (t, r, u) in stats.items():
    print(f'{n:8} in-image dwords {t:8}  relocated {r:8}  NOT relocated {u:8}  e.g. {samples[n][:5]}')
