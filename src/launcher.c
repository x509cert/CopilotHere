/* launcher.c - CopilotHere.exe "<folder>"
 *
 * The sparse package needs an Application executable; this is it. Also usable
 * from a classic (Win10 / "Show more options") registry verb with "%V".
 */
#include "common.h"

int WINAPI wWinMain(
    _In_ HINSTANCE hInst, _In_opt_ HINSTANCE hPrev,
    _In_ PWSTR cmdLine, _In_ int nShow)
{
    int argc = 0;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    HRESULT hr;
    size_t n;
    (void)hInst; (void)hPrev; (void)cmdLine; (void)nShow;

    if (!argv || argc != 2) {
        MessageBoxW(NULL, L"Usage: CopilotHere.exe \"<folder>\"", APP_TITLE, MB_OK | MB_ICONINFORMATION);
        if (argv) LocalFree(argv);
        return 2;
    }

    /* "%V" on a drive root arrives as  C:"  because \" is an escaped quote. */
    n = wcslen(argv[1]);
    if (n && argv[1][n - 1] == L'"') argv[1][n - 1] = L'\\';

    hr = LaunchCopilotInFolder(argv[1]);
    if (FAILED(hr)) ReportLaunchError(hr);

    LocalFree(argv);
    return SUCCEEDED(hr) ? 0 : 1;
}
