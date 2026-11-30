/* Offline WinHTTP stub for the HappyWars Local Launcher (Offline=1).
 * Placed next to HappyWars.exe as winhttp.dll (WinHTTP is not a KnownDLL, so the game folder copy is loaded first).
 * Every export is forwarded to winhttp_sys.dll (a copy of this machine's own SysWOW64\winhttp.dll, see winhttp.def),
 * except the two calls that would reach the network, which fail exactly like an unreachable host:
 *   WinHttpConnect      -> NULL,  GetLastError() = ERROR_WINHTTP_CANNOT_CONNECT (12029)
 *   WinHttpSendRequest  -> FALSE, GetLastError() = ERROR_WINHTTP_CANNOT_CONNECT (12029)
 * Steam is unaffected (steam_api talks to the local Steam client). Each blocked call is appended to
 * offline_winhttp.log next to the game (host and port only).
 * Build (x86): cl /nologo /O2 /LD offline_winhttp.c /link /DEF:winhttp.def /OUT:winhttp.dll kernel32.lib */
#include <windows.h>
#include <stdio.h>
#include "forwards.h"

#define ERROR_WINHTTP_CANNOT_CONNECT 12029

static void LogBlocked(const char *what, const wchar_t *host, unsigned port)
{
    wchar_t path[MAX_PATH];
    DWORD n = GetModuleFileNameW(NULL, path, MAX_PATH);
    while (n > 0 && path[n - 1] != L'\\') --n;
    path[n] = 0;
    wcscat_s(path, MAX_PATH, L"offline_winhttp.log");
    FILE *f = NULL;
    if (_wfopen_s(&f, path, L"a, ccs=UTF-8") == 0 && f) {
        SYSTEMTIME t; GetLocalTime(&t);
        fwprintf(f, L"%04u-%02u-%02u %02u:%02u:%02u blocked %S %ls:%u\n", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute,
                 t.wSecond, what, host ? host : L"?", port);
        fclose(f);
    }
}

__declspec(dllexport) void *__stdcall Offline_WinHttpConnect(void *hSession, const wchar_t *server, unsigned short port, DWORD reserved)
{
    (void)hSession; (void)reserved;
    LogBlocked("WinHttpConnect", server, port);
    SetLastError(ERROR_WINHTTP_CANNOT_CONNECT);
    return NULL;
}

__declspec(dllexport) BOOL __stdcall Offline_WinHttpSendRequest(void *hRequest, const wchar_t *headers, DWORD headersLen,
                                                                void *optional, DWORD optionalLen, DWORD totalLen, DWORD_PTR ctx)
{
    (void)hRequest; (void)headers; (void)headersLen; (void)optional; (void)optionalLen; (void)totalLen; (void)ctx;
    LogBlocked("WinHttpSendRequest", NULL, 0);
    SetLastError(ERROR_WINHTTP_CANNOT_CONNECT);
    return FALSE;
}

BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID r) { (void)h; (void)reason; (void)r; return TRUE; }
