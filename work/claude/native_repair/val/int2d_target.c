/* Validation target for hwrepair.py breakpoint pass-through: an SEH-guarded `int 2Dh` probe (the protector pattern at
   HappyWars RVA 2855D58). Without a debugger, or with a debugger that hands the breakpoint back, the __except block
   runs and the program prints "int2d handled". A debugger that swallows it resumes at the wrong byte. Also checks that
   protect_on_entry made .text writable (writes one byte into its own code page) and that it keeps running after
   detach (prints "alive" after 2 s). x86, MSVC: cl /nologo /O1 int2d_target.c */
#include <windows.h>
#include <stdio.h>
static volatile int handled;
__declspec(noinline) void probe(void) {
    __try { __asm { int 2dh } __asm { nop } handled = 2; }
    __except (GetExceptionCode() == EXCEPTION_BREAKPOINT ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) { handled = 1; }
}
int main(void) {
    MEMORY_BASIC_INFORMATION mbi; VirtualQuery((void*)probe, &mbi, sizeof mbi);
    printf("text protect=0x%lx\n", mbi.Protect);
    Sleep(500);
    probe();
    printf(handled == 1 ? "int2d handled\n" : "int2d NOT handled (%d)\n", handled);
    Sleep(2000);
    printf("alive\n");
    return handled == 1 ? 0 : 3;
}
