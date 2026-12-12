/* launch.c - start GitHub Copilot CLI in a folder.
 *
 * Default:  wt.exe -d "<folder>" "<pwsh.exe>" -NoLogo -NoExit -Command copilot
 * No wt:    same shell in a new console window, cwd = folder
 *
 * Shell (auto): PowerShell 7 (pwsh.exe) if installed, else Windows PowerShell.
 *
 * The folder path is never handed to the shell as text: it goes to wt.exe as
 * a properly quoted argv element, or to CreateProcess as lpCurrentDirectory.
 * Shell and Terminal executables use absolute paths; the configured command
 * is resolved by the shell.
 *
 * Config (optional), HKCU\Software\CopilotHere:
 *   Command     REG_SZ    command run in the shell   (default "copilot")
 *   Shell       REG_SZ    auto | pwsh | powershell | cmd       (default auto)
 *   UseTerminal REG_DWORD 1 = Windows Terminal, 0 = classic console (default 1)
 */
#include "common.h"
#include <userenv.h>

#define CFG_KEY L"Software\\CopilotHere"

typedef struct {
    _Field_size_(cap) PWSTR buf;
    size_t cap, len;
    BOOL   overflow;
} WStr;

static void PutCh(_Inout_ WStr *s, WCHAR c)
{
    if (s->len + 1 < s->cap) { s->buf[s->len++] = c; s->buf[s->len] = 0; }
    else s->overflow = TRUE;
}

static void Put(_Inout_ WStr *s, _In_z_ PCWSTR t)
{
    while (*t) PutCh(s, *t++);
}

/* Quote one argument per CommandLineToArgvW rules.
 * escapeSemicolon: wt.exe treats ';' as a command separator; "\;" is literal. */
static void PutQuoted(_Inout_ WStr *s, _In_z_ PCWSTR arg, BOOL escapeSemicolon)
{
    PutCh(s, L'"');
    while (*arg) {
        size_t bs = 0;
        while (*arg == L'\\') { ++bs; ++arg; }
        if (*arg == 0) {                     /* trailing backslashes precede the closing quote */
            while (bs--) { PutCh(s, L'\\'); PutCh(s, L'\\'); }
            break;
        }
        if (*arg == L'"') {                  /* not legal in paths, handled for correctness */
            while (bs--) { PutCh(s, L'\\'); PutCh(s, L'\\'); }
            PutCh(s, L'\\');
        } else {
            while (bs--) PutCh(s, L'\\');
            if (escapeSemicolon && *arg == L';') PutCh(s, L'\\');
        }
        PutCh(s, *arg++);
    }
    PutCh(s, L'"');
}

static void ReadConfig(
    _Out_writes_z_(cchCmd) PWSTR cmd,
    _In_range_(8, STRSAFE_MAX_CCH) DWORD cchCmd,
    _Out_writes_z_(cchShell) PWSTR shell,
    _In_range_(5, STRSAFE_MAX_CCH) DWORD cchShell,
    _Out_ DWORD *useTerminal)
{
    DWORD cb, v = 1, cbv = sizeof v;

    cb = cchCmd * sizeof(WCHAR);
    if (RegGetValueW(HKEY_CURRENT_USER, CFG_KEY, L"Command", RRF_RT_REG_SZ,
                     NULL, cmd, &cb) != ERROR_SUCCESS || !cmd[0])
        StringCchCopyW(cmd, cchCmd, L"copilot");

    cb = cchShell * sizeof(WCHAR);
    if (RegGetValueW(HKEY_CURRENT_USER, CFG_KEY, L"Shell", RRF_RT_REG_SZ,
                     NULL, shell, &cb) != ERROR_SUCCESS || !shell[0])
        StringCchCopyW(shell, cchShell, L"auto");

    if (RegGetValueW(HKEY_CURRENT_USER, CFG_KEY, L"UseTerminal", RRF_RT_REG_DWORD,
                     NULL, &v, &cbv) != ERROR_SUCCESS)
        v = 1;
    *useTerminal = v;
}

/* Exists as a file (app-execution aliases are reparse-point files). */
_Check_return_
static BOOL FileExists(_In_z_ PCWSTR path)
{
    DWORD a = GetFileAttributesW(path);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

_Check_return_ _Success_(return != FALSE)
static BOOL KnownFolderFile(
    _In_ REFKNOWNFOLDERID id, _In_z_ PCWSTR rel,
    _Out_writes_z_(cch) PWSTR out, _In_range_(1, STRSAFE_MAX_CCH) DWORD cch)
{
    PWSTR base = NULL;
    HRESULT hr = SHGetKnownFolderPath(id, 0, NULL, &base);
    if (SUCCEEDED(hr)) {
        hr = StringCchPrintfW(out, cch, L"%s\\%s", base, rel);
        CoTaskMemFree(base);
    }
    return SUCCEEDED(hr) && FileExists(out);
}

_Check_return_ _Success_(return != FALSE)
static BOOL SystemFile(
    _In_z_ PCWSTR rel, _Out_writes_z_(cch) PWSTR out,
    _In_range_(1, STRSAFE_MAX_CCH) DWORD cch)
{
    UINT n = GetSystemDirectoryW(out, cch);
    return n && n < cch &&
           SUCCEEDED(StringCchCatW(out, cch, L"\\")) &&
           SUCCEEDED(StringCchCatW(out, cch, rel)) &&
           FileExists(out);
}

/* PowerShell 7: MSI install, then Store / winget msix (app-execution alias). */
_Check_return_ _Success_(return != FALSE)
static BOOL FindPwsh(
    _Out_writes_z_(cch) PWSTR out, _In_range_(1, STRSAFE_MAX_CCH) DWORD cch)
{
    return KnownFolderFile(&FOLDERID_ProgramFiles, L"PowerShell\\7\\pwsh.exe", out, cch) ||
           KnownFolderFile(&FOLDERID_LocalAppData, L"Microsoft\\WindowsApps\\pwsh.exe", out, cch);
}

_Check_return_ _Success_(return != FALSE)
static BOOL FindWinPS(
    _Out_writes_z_(cch) PWSTR out, _In_range_(1, STRSAFE_MAX_CCH) DWORD cch)
{
    return SystemFile(L"WindowsPowerShell\\v1.0\\powershell.exe", out, cch);
}

/* Locale-independent comparison for ASCII configuration keywords. */
_Check_return_
static BOOL EqualsIgnoreCase(_In_z_ PCWSTR a, _In_z_ PCWSTR b)
{
    return CompareStringOrdinal(a, -1, b, -1, TRUE) == CSTR_EQUAL;
}

/* Resolve the shell exe and the switches that precede the user command. */
_Check_return_
static HRESULT ResolveShell(
    _In_z_ PCWSTR cfg, _Out_writes_z_(cch) PWSTR exe,
    _In_range_(1, STRSAFE_MAX_CCH) DWORD cch, _Outptr_result_z_ PCWSTR *args)
{
    BOOL ok;
    *args = L" -NoLogo -NoExit -Command ";

    if (EqualsIgnoreCase(cfg, L"cmd")) {
        *args = L" /d /k set \"NoDefaultCurrentDirectoryInExePath=1\" & ";
        ok = SystemFile(L"cmd.exe", exe, cch);
    } else if (EqualsIgnoreCase(cfg, L"pwsh")) {
        ok = FindPwsh(exe, cch);
    } else if (EqualsIgnoreCase(cfg, L"powershell")) {
        ok = FindWinPS(exe, cch);
    } else {                                    /* auto */
        ok = FindPwsh(exe, cch) || FindWinPS(exe, cch);
    }
    return ok ? S_OK : HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
}

/* wt.exe is an app-execution alias in %LOCALAPPDATA%\Microsoft\WindowsApps */
_Check_return_ _Success_(return != FALSE)
static BOOL GetTerminalPath(
    _Out_writes_z_(cch) PWSTR out, _In_range_(1, STRSAFE_MAX_CCH) DWORD cch)
{
    return KnownFolderFile(&FOLDERID_LocalAppData, L"Microsoft\\WindowsApps\\wt.exe", out, cch);
}

_Use_decl_annotations_
HRESULT LaunchCopilotInFolder(PCWSTR folder)
{
    WCHAR userCmd[1024], shellCfg[32], shellExe[MAX_PATH], wtExe[MAX_PATH];
    PCWSTR shellArgs;
    DWORD useTerminal, attrs, flags;
    BOOL viaWt;
    WStr cl = { 0 };
    HRESULT hr = S_OK;
    LPVOID env = NULL;
    HANDLE tok = NULL;
    STARTUPINFOW si = { .cb = sizeof si };
    PROCESS_INFORMATION pi;

    attrs = GetFileAttributesW(folder);
    if (attrs == INVALID_FILE_ATTRIBUTES) return HRESULT_FROM_WIN32(GetLastError());
    if (!(attrs & FILE_ATTRIBUTE_DIRECTORY)) return HRESULT_FROM_WIN32(ERROR_DIRECTORY);

    ReadConfig(userCmd, ARRAYSIZE(userCmd), shellCfg, ARRAYSIZE(shellCfg), &useTerminal);
    hr = ResolveShell(shellCfg, shellExe, ARRAYSIZE(shellExe), &shellArgs);
    if (FAILED(hr)) return hr;
    viaWt = useTerminal && GetTerminalPath(wtExe, ARRAYSIZE(wtExe));

    cl.cap = 2 * wcslen(folder) + 2 * (wcslen(shellExe) + MAX_PATH) + wcslen(shellArgs) + wcslen(userCmd) + 32;
    cl.buf = (PWSTR)HeapAlloc(GetProcessHeap(), 0, cl.cap * sizeof(WCHAR));
    if (!cl.buf) return E_OUTOFMEMORY;
    cl.buf[0] = 0;

    if (viaWt) {
        PutQuoted(&cl, wtExe, FALSE);
        Put(&cl, L" -d ");
        PutQuoted(&cl, folder, TRUE);
        PutCh(&cl, L' ');
    }
    PutQuoted(&cl, shellExe, FALSE);
    Put(&cl, shellArgs);
    Put(&cl, userCmd);

    if (cl.overflow) { HeapFree(GetProcessHeap(), 0, cl.buf); return E_UNEXPECTED; }

    /* Fresh environment from the registry, so a PATH updated by installing
       Copilot CLI after Explorer started is picked up. */
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY | TOKEN_DUPLICATE, &tok)) {
        if (!CreateEnvironmentBlock(&env, tok, FALSE)) env = NULL;
        CloseHandle(tok);
    }

    flags = CREATE_UNICODE_ENVIRONMENT | (viaWt ? 0 : CREATE_NEW_CONSOLE);
    if (CreateProcessW(viaWt ? wtExe : shellExe, cl.buf, NULL, NULL, FALSE,
                       flags, env, folder, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    } else {
        hr = HRESULT_FROM_WIN32(GetLastError());
    }

    if (env) DestroyEnvironmentBlock(env);
    HeapFree(GetProcessHeap(), 0, cl.buf);
    return hr;
}

_Use_decl_annotations_
void ReportLaunchError(HRESULT hr)
{
    WCHAR msg[512], text[768];
    if (!FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                        NULL, (DWORD)hr, 0, msg, ARRAYSIZE(msg), NULL))
        StringCchPrintfW(msg, ARRAYSIZE(msg), L"HRESULT 0x%08lX", (unsigned long)hr);
    StringCchPrintfW(text, ARRAYSIZE(text), L"Could not start GitHub Copilot.\n\n%s", msg);
    MessageBoxW(NULL, text, APP_TITLE, MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
}
