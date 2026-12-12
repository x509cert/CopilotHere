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

### Compiler code analysis

To run MSVC native code analysis while compiling both binaries:

```bat
build.cmd /analyze
```

This adds `/analyze /WX`: compiler and analysis warnings fail the build. Windows SDK
and CRT headers (angle-bracket includes) are treated as external and excluded from
analysis (`/external:anglebrackets /analyze:external-`), so only project code is
analyzed. Diagnostics appear in the console and in `obj\dll-analysis.xml` and
`obj\exe-analysis.xml`.
Use a Native Tools Command Prompt for the target architecture. `build.cmd /?`
prints usage; unrecognized options fail rather than silently skipping analysis.
Without `/analyze`, the normal build is unchanged.

Both modes keep `/W4`, `/sdl`, `/GS`, Control Flow Guard, ASLR, and DEP enabled;
CET compatibility is enabled for x86/x64 only. SAL annotations describe pointer
nullability, buffer sizes, string termination, and output ownership for the
analyzer. These checks support an SDL review but do not establish SDL compliance
or replace runtime testing.

## Config (optional), `HKCU\Software\CopilotHere`
| Value | Type | Default | |
|---|---|---|---|
| `Command` | REG_SZ | `copilot` | Command run in the shell, for example `copilot --resume` |
| `Shell` | REG_SZ | `auto` | `auto`, `pwsh`, `powershell`, or `cmd`; `auto` prefers PowerShell 7, then Windows PowerShell |
| `UseTerminal` | REG_DWORD | `1` | `0` opens the selected shell in a classic console instead of Windows Terminal |

```bat
reg add HKCU\Software\CopilotHere /v Command /t REG_SZ /d "copilot --resume" /f
```
`Command` is shell program text, not a quoted executable name. It passes through
the selected shell and, when used, wt's argument parser; a `;` can split it into
separate wt commands. Treat this same-user setting and the shell's PATH as trusted.

## Security notes
- The folder path never reaches `cmd.exe` as text. It goes to `wt -d` as a quoted argv element (with `;` escaped as `\;` and trailing backslashes doubled), or to `CreateProcess` as `lpCurrentDirectory`. A folder named `a&calc` is harmless.
- Shell and Terminal executables are resolved to absolute paths. This does not prevent the shell from searching for the configured `Command`.
- In `Shell=cmd` mode, the child CMD sets `NoDefaultCurrentDirectoryInExePath` before running the configured command, preventing implicit command lookup in the selected folder. The configured command and PATH remain trusted inputs. Default PowerShell mode does not implicitly search the current directory.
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
