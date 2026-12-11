/* launch.c - start GitHub Copilot CLI in a folder.
 *
 * Default:  wt.exe -d "<folder>" "<pwsh.exe>" -NoLogo -NoExit -Command copilot
 * No wt:    same shell in a new console window, cwd = folder
 *
 * Shell (auto): PowerShell 7 (pwsh.exe) if installed, else Windows PowerShell.
 *
 * The folder path is never handed to the shell as text: it goes to wt.exe as
 * a properly quoted argv element, or to CreateProcess as lpCurrentDirectory.
 * All executables are resolved to absolute paths (no search-path lookup).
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
    PWSTR  buf;
    size_t cap, len;
    BOOL   overflow;
} WStr;

static void PutCh(WStr *s, WCHAR c)
{
    if (s->len + 1 < s->cap) { s->buf[s->len++] = c; s->buf[s->len] = 0; }
    else s->overflow = TRUE;
}

static void Put(WStr *s, PCWSTR t)
{
    while (*t) PutCh(s, *t++);
}

/* Quote one argument per CommandLineToArgvW rules.
 * escapeSemicolon: wt.exe treats ';' as a command separator; "\;" is literal. */
static void PutQuoted(WStr *s, PCWSTR arg, BOOL escapeSemicolon)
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

static void ReadConfig(PWSTR cmd, DWORD cchCmd, PWSTR shell, DWORD cchShell, DWORD *useTerminal)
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
static BOOL FileExists(PCWSTR path)
{
    DWORD a = GetFileAttributesW(path);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

static BOOL KnownFolderFile(REFKNOWNFOLDERID id, PCWSTR rel, PWSTR out, DWORD cch)
{
    PWSTR base = NULL;
    HRESULT hr = SHGetKnownFolderPath(id, 0, NULL, &base);
    if (SUCCEEDED(hr)) {
        hr = StringCchPrintfW(out, cch, L"%s\\%s", base, rel);
        CoTaskMemFree(base);
    }
    return SUCCEEDED(hr) && FileExists(out);
}

static BOOL SystemFile(PCWSTR rel, PWSTR out, DWORD cch)
{
    UINT n = GetSystemDirectoryW(out, cch);
    return n && n < cch &&
           SUCCEEDED(StringCchCatW(out, cch, L"\\")) &&
           SUCCEEDED(StringCchCatW(out, cch, rel)) &&
           FileExists(out);
}

/* PowerShell 7: MSI install, then Store / winget msix (app-execution alias). */
static BOOL FindPwsh(PWSTR out, DWORD cch)
{
    return KnownFolderFile(&FOLDERID_ProgramFiles, L"PowerShell\\7\\pwsh.exe", out, cch) ||
           KnownFolderFile(&FOLDERID_LocalAppData, L"Microsoft\\WindowsApps\\pwsh.exe", out, cch);
}

static BOOL FindWinPS(PWSTR out, DWORD cch)
{
    return SystemFile(L"WindowsPowerShell\\v1.0\\powershell.exe", out, cch);
}

/* Resolve the shell exe and the switches that precede the user command. */
static HRESULT ResolveShell(PCWSTR cfg, PWSTR exe, DWORD cch, PCWSTR *args)
{
    BOOL ok;
    *args = L" -NoLogo -NoExit -Command ";

    if (!lstrcmpiW(cfg, L"cmd")) {
        *args = L" /k ";
        ok = SystemFile(L"cmd.exe", exe, cch);
    } else if (!lstrcmpiW(cfg, L"pwsh")) {
        ok = FindPwsh(exe, cch);
    } else if (!lstrcmpiW(cfg, L"powershell")) {
        ok = FindWinPS(exe, cch);
    } else {                                    /* auto */
        ok = FindPwsh(exe, cch) || FindWinPS(exe, cch);
    }
    return ok ? S_OK : HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
}

/* wt.exe is an app-execution alias in %LOCALAPPDATA%\Microsoft\WindowsApps */
static BOOL GetTerminalPath(PWSTR out, DWORD cch)
{
    return KnownFolderFile(&FOLDERID_LocalAppData, L"Microsoft\\WindowsApps\\wt.exe", out, cch);
}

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

void ReportLaunchError(HRESULT hr)
{
    WCHAR msg[512], text[768];
    if (!FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                        NULL, (DWORD)hr, 0, msg, ARRAYSIZE(msg), NULL))
        StringCchPrintfW(msg, ARRAYSIZE(msg), L"HRESULT 0x%08lX", (unsigned long)hr);
    StringCchPrintfW(text, ARRAYSIZE(text), L"Could not start GitHub Copilot.\n\n%s", msg);
    MessageBoxW(NULL, text, APP_TITLE, MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
}
