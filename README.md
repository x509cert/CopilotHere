# Open in GitHub Copilot — Explorer context menu (pure C)

This adds **Open in GitHub Copilot** to the top-level Windows 11 context menu for folders and folder backgrounds. The command opens Windows Terminal in that folder and runs `copilot` (GitHub Copilot CLI).

## Layout
| File | Purpose |
|---|---|
| `src/dll.c` | `IExplorerCommand` + `IObjectWithSite` COM server, with hand-built vtables |
| `src/launch.c` | Builds the command line and calls `CreateProcessW` (shared by the DLL and the EXE) |
| `src/launcher.c` | `CopilotHere.exe "<folder>"`. This is the Application entry the sparse package requires, and you can also use it from a classic verb |
| `package/AppxManifest.xml` | Sparse package: `desktop4:FileExplorerContextMenus` + `com:SurrogateServer` |
| `build.cmd` / `install.ps1` / `uninstall.ps1` | Build, sign + register, and remove |

## Prereqs
- Windows 11 (or Windows 10 2004 and later for the sparse package; the verb only shows in the modern menu on Windows 11)
- Visual Studio Build Tools (MSVC) and the Windows 10/11 SDK (for `makeappx` and `signtool`)
- GitHub Copilot CLI on PATH: `winget install GitHub.Copilot` or `npm i -g @github/copilot`

## Build and install
```bat
:: x64 Native Tools Command Prompt for VS
build.cmd
powershell -ExecutionPolicy Bypass -File install.ps1
```
`install.ps1` runs non-elevated. It shows one UAC prompt to put the self-signed cert in `LocalMachine\TrustedPeople`.

## Config (optional), `HKCU\Software\CopilotHere`
| Value | Type | Default | |
|---|---|---|---|
| `Command` | REG_SZ | `copilot` | Command run in the shell, for example `copilot --resume` |
| `UseTerminal` | REG_DWORD | `1` | `0` uses a classic `cmd.exe` console instead of Windows Terminal |

```bat
reg add HKCU\Software\CopilotHere /v Command /t REG_SZ /d "copilot --resume" /f
```
`Command` passes through `cmd /k` and wt's argument parser, so a `;` in it splits it into separate wt commands.

## Security notes
- The folder path never reaches `cmd.exe` as text. It goes to `wt -d` as a quoted argv element (with `;` escaped as `\;` and trailing backslashes doubled), or to `CreateProcess` as `lpCurrentDirectory`. A folder named `a&calc` is harmless.
- `cmd.exe` comes from `GetSystemDirectoryW` and `wt.exe` from `FOLDERID_LocalAppData\Microsoft\WindowsApps`, both as absolute paths, so no search-path lookup happens.
- The environment is rebuilt with `CreateEnvironmentBlock`, so a PATH change made after Explorer started is picked up.
- The signing key is generated non-exportable in `CurrentUser\My`. Trusting it in `TrustedPeople` lets that key sign packages this machine will install, so remove it with `uninstall.ps1 -RemoveCert` when you're done.
- The DLL loads from `%LOCALAPPDATA%\Programs\CopilotHere`, which is user-writable. That's the normal trade-off for a per-user install; install to `Program Files` if you want it admin-only.

## Uninstall
```powershell
powershell -ExecutionPolicy Bypass -File uninstall.ps1 [-RemoveCert]
```

## Classic menu / Windows 10 (optional)
```bat
reg add "HKCU\Software\Classes\Directory\shell\CopilotHere" /ve /d "Open in GitHub Copilot" /f
reg add "HKCU\Software\Classes\Directory\shell\CopilotHere" /v Icon /d "%LOCALAPPDATA%\Programs\CopilotHere\CopilotHere.exe" /f
reg add "HKCU\Software\Classes\Directory\shell\CopilotHere\command" /ve /d "\"%LOCALAPPDATA%\Programs\CopilotHere\CopilotHere.exe\" \"%V\"" /f
```

## Notes
- CLSID `{7C2B4E91-3A6D-4F58-9E1B-2D8C5A0F6B13}` is used in both `dll.c` and the manifest. If you change it, change it in both places.
- Reinstalling restarts Explorer, because Explorer keeps the DLL loaded.
