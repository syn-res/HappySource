/* x86 validation target for hwcapture.py (not game code). It mimics the shapes the capture plans need: a function
   called through a vtable with ECX = object, a global float step written by a SetFps-like function, a data field read
   through a pointer, and a self-modifying "decode" before the code runs (the breakpoint arms only after decoding). */
#include <windows.h>
#include <stdio.h>

typedef struct Obj Obj;
typedef struct { void(__fastcall* slot0)(Obj*); int(__fastcall* slot1)(Obj*, int); } VTable;
struct Obj { const VTable* vt; int a; float radius; char pad[0x40]; };

volatile float g_step;           /* like 0x11752918 */
volatile int g_fps;

__declspec(noinline) void __fastcall SetFps(int fps) { g_fps = fps; g_step = 1.0f / (float)fps; }
__declspec(noinline) void __fastcall Slot0(Obj* o) { o->a += 1; }
__declspec(noinline) int __fastcall Slot1(Obj* o, int x) { return o->a + x + (int)o->radius; }
static const VTable kVt = {Slot0, Slot1};

__declspec(noinline) float ReadRadius(const Obj* o) { return o->radius; }

int main(void) {
    Obj o = {&kVt, 5, 240.0f};
    char marker[] = "HWCAPTURE-TARGET-READY";
    printf("%s base=%p SetFps=%p Slot1=%p obj=%p radius@%p\n", marker, (void*)GetModuleHandleA(NULL), (void*)SetFps,
           (void*)Slot1, (void*)&o, (void*)&o.radius);
    fflush(stdout);
    Sleep(300);                                   /* time for the debugger to arm after "decoding" */
    for (int i = 0; i < 3; ++i) {
        SetFps(i == 0 ? 30 : 60);
        o.vt->slot0(&o);
        volatile int r = o.vt->slot1(&o, i);
        volatile float rr = ReadRadius(&o);
        (void)r; (void)rr;
        Sleep(50);
    }
    printf("done a=%d step=%f\n", o.a, g_step);
    return 0;
}
