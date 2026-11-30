"""Minimal Direct3D 9 probe: Direct3DCreate9 + IDirect3D9::CreateDevice (HAL) on a hidden window, windowed and
hardware/software vertex processing. Prints HRESULTs. No game code involved.
  python -B d3d9_probe.py"""
import ctypes as C
from ctypes import wintypes as W

u32, d3d9 = C.windll.user32, C.windll.d3d9
u32.CreateWindowExW.restype = W.HWND
u32.CreateWindowExW.argtypes = [W.DWORD, W.LPCWSTR, W.LPCWSTR, W.DWORD, C.c_int, C.c_int, C.c_int, C.c_int,
                                W.HWND, W.HMENU, W.HINSTANCE, W.LPVOID]
hwnd = u32.CreateWindowExW(0, 'STATIC', 'd3d9probe', 0x80000000, 0, 0, 640, 480, None, None, None, None)
d3d9.Direct3DCreate9.restype = C.c_void_p
d3d = d3d9.Direct3DCreate9(32)
print('Direct3DCreate9', hex(d3d or 0), 'pointer bits', C.sizeof(C.c_void_p) * 8)
vt = C.cast(C.cast(d3d, C.POINTER(C.c_void_p))[0], C.POINTER(C.c_void_p))
GetAdapterCount = C.WINFUNCTYPE(C.c_uint, C.c_void_p)(vt[4])
print('adapters', GetAdapterCount(d3d))


class PP(C.Structure):   # D3DPRESENT_PARAMETERS
    _fields_ = [('BackBufferWidth', C.c_uint), ('BackBufferHeight', C.c_uint), ('BackBufferFormat', C.c_uint),
                ('BackBufferCount', C.c_uint), ('MultiSampleType', C.c_uint), ('MultiSampleQuality', C.c_uint),
                ('SwapEffect', C.c_uint), ('hDeviceWindow', W.HWND), ('Windowed', W.BOOL),
                ('EnableAutoDepthStencil', W.BOOL), ('AutoDepthStencilFormat', C.c_uint), ('Flags', C.c_uint),
                ('FullScreen_RefreshRateInHz', C.c_uint), ('PresentationInterval', C.c_uint)]


CreateDevice = C.WINFUNCTYPE(C.c_long, C.c_void_p, C.c_uint, C.c_uint, W.HWND, C.c_uint, C.POINTER(PP),
                             C.POINTER(C.c_void_p))(vt[16])
for name, flags in (('HW vertex', 0x40), ('SW vertex', 0x20), ('mixed', 0x80)):
    for depth in (False, True):
        pp = PP(640, 480, 0, 1, 0, 0, 1, hwnd, True, depth, 75 if depth else 0, 0, 0, 0)  # D3DFMT_D24S8 = 75
        dev = C.c_void_p()
        hr = CreateDevice(d3d, 0, 1, hwnd, flags, C.byref(pp), C.byref(dev))   # D3DDEVTYPE_HAL = 1
        print(f'CreateDevice HAL {name} depth={depth}: hr=0x{hr & 0xffffffff:08X} device={hex(dev.value or 0)}')
        if dev.value:
            dvt = C.cast(C.cast(dev, C.POINTER(C.c_void_p))[0], C.POINTER(C.c_void_p))
            C.WINFUNCTYPE(C.c_ulong, C.c_void_p)(dvt[2])(dev)
