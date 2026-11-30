import recover
import struct
im=recover.resolver.Image()
for rva,size in ((0x28a0426,20),(0x378e55,10)):
    raw=im.read(rva,size)
    print(hex(rva),raw.hex(),im.executable(rva))
    if size==20:
        target=rva+15+struct.unpack_from('<i',raw,11)[0]
        print('target',hex(target),im.read(target,10).hex())
for r in (0x4f1240,0xed7076,0xed0620):print(hex(r),im.executable(r))
needle=b'scr_AddStandbyEnemyCallback\0'
at=im.data.find(needle)
print('name offset',hex(at),'pefile rva',hex(im.pe.get_rva_from_offset(at)))
push=b'\x68'+struct.pack('<I',im.base+im.pe.get_rva_from_offset(at))
at=im.data.find(push)
print('push offset',hex(at),'pefile rva',hex(im.pe.get_rva_from_offset(at)))
print('raw name',im.read(0x140b908,64))
