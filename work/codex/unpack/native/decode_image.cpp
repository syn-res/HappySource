// Isolated x86 startup-decoder harness. Does not invoke the game's entrypoint,
// resolve its launcher/Steam imports, create a game window, or load game DLLs.
#include <windows.h>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <initializer_list>

static DWORD exceptionCode;
static void* exceptionAddress;
static LONG Filter(EXCEPTION_POINTERS* p) {
    exceptionCode = p->ExceptionRecord->ExceptionCode;
    exceptionAddress = p->ExceptionRecord->ExceptionAddress;
    return EXCEPTION_EXECUTE_HANDLER;
}
static int CallDecoder(void* address) {
    __try {
        reinterpret_cast<void(__cdecl*)()>(address)();
        return 0;
    } __except(Filter(GetExceptionInformation())) {
        return 1;
    }
}
static void __cdecl UnexpectedImport() {
    std::fprintf(stderr, "Stopped: decoder called an unexpected import.\n");
    ExitProcess(25);
}
static bool Save(const wchar_t* path, const void* bytes, DWORD length) {
    HANDLE f = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD n = 0;
    bool ok = WriteFile(f, bytes, length, &n, nullptr) && n == length;
    CloseHandle(f);
    return ok;
}
int wmain(int argc, wchar_t** argv) {
    if (sizeof(void*) != 4 || argc != 3) {
        std::fprintf(stderr, "Usage (32-bit build): hw_decode_image INPUT_EXE OUTPUT_DIRECTORY\n");
        return 2;
    }
    HANDLE f = CreateFileW(argv[1], GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return 3;
    DWORD length = GetFileSize(f, nullptr), n = 0;
    if (length != 40620544) { CloseHandle(f); return 13; }
    auto raw = static_cast<BYTE*>(std::malloc(length));
    bool read = raw && ReadFile(f, raw, length, &n, nullptr) && n == length;
    CloseHandle(f);
    if (!read) return 4;
    auto dos = reinterpret_cast<IMAGE_DOS_HEADER*>(raw);
    auto nt = reinterpret_cast<IMAGE_NT_HEADERS32*>(raw + dos->e_lfanew);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || nt->Signature != IMAGE_NT_SIGNATURE ||
        nt->OptionalHeader.ImageBase != 0x400000 || nt->FileHeader.Machine != IMAGE_FILE_MACHINE_I386) return 5;
    DWORD imageSize = nt->OptionalHeader.SizeOfImage;
    auto image = static_cast<BYTE*>(VirtualAlloc(reinterpret_cast<void*>(0x400000), imageSize,
                                                 MEM_RESERVE|MEM_COMMIT, PAGE_EXECUTE_READWRITE));
    if (!image) image = static_cast<BYTE*>(VirtualAlloc(reinterpret_cast<void*>(0x10000000),imageSize,
                                                        MEM_RESERVE|MEM_COMMIT,PAGE_EXECUTE_READWRITE));
    if (!image) { std::printf("VirtualAlloc failed: %lu\n",GetLastError()); return 6; }
    std::memcpy(image, raw, nt->OptionalHeader.SizeOfHeaders);
    auto sections = IMAGE_FIRST_SECTION(nt);
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
        std::memcpy(image+sections[i].VirtualAddress, raw+sections[i].PointerToRawData, sections[i].SizeOfRawData);
    }
    DWORD delta = reinterpret_cast<DWORD>(image)-nt->OptionalHeader.ImageBase;
    unsigned relocated=0;
    if (delta) {
        auto directory=nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC];
        DWORD offset=directory.VirtualAddress;
        while(offset<directory.VirtualAddress+directory.Size) {
            auto block=reinterpret_cast<IMAGE_BASE_RELOCATION*>(image+offset);
            if(block->SizeOfBlock<8) return 11;
            auto fixups=reinterpret_cast<WORD*>(block+1);
            for(DWORD i=0;i<(block->SizeOfBlock-8)/2;++i) {
                WORD type=fixups[i]>>12;
                DWORD target=block->VirtualAddress+(fixups[i]&0xfff);
                if(type==IMAGE_REL_BASED_HIGHLOW) {
                    *reinterpret_cast<DWORD*>(image+target)+=delta;
                    ++relocated;
                } else if(type!=IMAGE_REL_BASED_ABSOLUTE) return 12;
            }
            offset+=block->SizeOfBlock;
        }
    }
    std::printf("Mapped base %p; applied %u ordinary PE relocations.\n",image,relocated);
    // Only these startup-memory APIs are allowed; all other imports terminate
    // the helper rather than running any application, launcher, network, or file code.
    auto descriptor = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(image +
        nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress);
    unsigned totalImports = 0;
    for (; descriptor->Name; ++descriptor) {
        const char* module = reinterpret_cast<char*>(image+descriptor->Name);
        auto names = reinterpret_cast<IMAGE_THUNK_DATA32*>(image+descriptor->OriginalFirstThunk);
        auto addresses = reinterpret_cast<IMAGE_THUNK_DATA32*>(image+descriptor->FirstThunk);
        for (; names->u1.AddressOfData; ++names, ++addresses) {
            FARPROC target = reinterpret_cast<FARPROC>(UnexpectedImport);
            if (!IMAGE_SNAP_BY_ORDINAL32(names->u1.Ordinal)) {
                auto imp = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(image+names->u1.AddressOfData);
                const char* name = reinterpret_cast<char*>(imp->Name);
                if (_stricmp(module,"KERNEL32.dll") == 0 &&
                    (!std::strcmp(name,"GetSystemInfo") || !std::strcmp(name,"VirtualQuery") || !std::strcmp(name,"VirtualProtect"))) {
                    target = GetProcAddress(GetModuleHandleW(L"kernel32.dll"),name);
                    std::printf("Allowed startup import: %s\n",name);
                }
            }
            addresses->u1.Function = reinterpret_cast<DWORD>(target);
            ++totalImports;
        }
    }
    std::printf("Mapped original image at %p (%lu bytes); %u imports sandboxed.\n",image,imageSize,totalImports);
    std::fflush(stdout);
    int status = 0;
    for (DWORD rva : {0x135fa65UL,0xc57a11UL}) {
        std::printf("Calling startup helper RVA %08lx...\n",rva);
        std::fflush(stdout);
        status = CallDecoder(image+rva);
        if (status) {
            std::printf("Stopped on exception %08lx at %p\n",exceptionCode,exceptionAddress);
            break;
        }
        std::printf("Helper returned. Target bytes:");
        for (unsigned j=0;j<16;++j) std::printf(" %02x",image[0xe9aa92+j]);
        std::printf("\n");
        std::fflush(stdout);
    }
    // Restore on-disk IAT values so output contains neither harness addresses
    // nor live OS pointers. Keep all original PE layout metadata unchanged.
    descriptor = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(image +
        nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress);
    for (; descriptor->Name; ++descriptor) {
        DWORD rva=descriptor->FirstThunk;
        DWORD end=rva;
        while (*reinterpret_cast<DWORD*>(image+end)) end+=4;
        for (unsigned s=0;s<nt->FileHeader.NumberOfSections;++s) {
            if (rva>=sections[s].VirtualAddress && rva<sections[s].VirtualAddress+sections[s].SizeOfRawData) {
                std::memcpy(image+rva,raw+sections[s].PointerToRawData+rva-sections[s].VirtualAddress,end-rva);
                break;
            }
        }
    }
    wchar_t path[32768];
    reinterpret_cast<IMAGE_NT_HEADERS32*>(image+dos->e_lfanew)->OptionalHeader.ImageBase=reinterpret_cast<DWORD>(image);
    swprintf_s(path,L"%s\\HappyWars.native-mapped.bin",argv[2]);
    if (!Save(path,image,imageSize)) return 8;
    DWORD changes=0;
    for (unsigned s=0;s<nt->FileHeader.NumberOfSections;++s) {
        auto& section=sections[s];
        auto original=raw+section.PointerToRawData;
        auto current=image+section.VirtualAddress;
        DWORD changed=0;
        for (DWORD j=0;j<section.SizeOfRawData;++j) if(original[j]!=current[j]) ++changed;
        std::printf("Section %.8s RVA %08lx changed %lu bytes\n",section.Name,section.VirtualAddress,changed);
        changes+=changed;
        std::memcpy(original,current,section.SizeOfRawData);
    }
    nt->OptionalHeader.ImageBase=reinterpret_cast<DWORD>(image);
    swprintf_s(path,L"%s\\HappyWars.native-analysis.exe",argv[2]);
    if (!Save(path,raw,length)) return 9;
    std::printf("Saved analysis-only images; total changed bytes: %lu.\n",changes);
    return status ? 10 : 0;
}
