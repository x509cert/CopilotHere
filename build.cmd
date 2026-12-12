@echo off
rem Build CopilotHere.dll + CopilotHere.exe with MSVC.
rem Run from an "x64 Native Tools Command Prompt for VS".
setlocal
cd /d "%~dp0"

where cl >nul 2>&1 || (echo cl.exe not found - open an x64 Native Tools Command Prompt. & exit /b 1)

if not exist bin mkdir bin
if not exist obj mkdir obj

set CFLAGS=/nologo /W4 /O2 /MT /GS /sdl /guard:cf /Qspectre- /DUNICODE /D_UNICODE
set LFLAGS=/DYNAMICBASE /NXCOMPAT /HIGHENTROPYVA /guard:cf
if /I "%VSCMD_ARG_TGT_ARCH%"=="x64" set LFLAGS=%LFLAGS% /CETCOMPAT
if /I "%VSCMD_ARG_TGT_ARCH%"=="x86" set LFLAGS=%LFLAGS% /CETCOMPAT
set LIBS=ole32.lib shell32.lib shlwapi.lib advapi32.lib user32.lib userenv.lib uuid.lib

rc /nologo /fo obj\res.res src\res.rc || goto :err

cl %CFLAGS% /LD src\dll.c src\launch.c /Foobj\ /Febin\CopilotHere.dll ^
   /link %LFLAGS% /DEF:src\CopilotHere.def obj\res.res %LIBS% || goto :err

cl %CFLAGS% src\launcher.c src\launch.c /Foobj\ /Febin\CopilotHere.exe ^
   /link %LFLAGS% /SUBSYSTEM:WINDOWS obj\res.res %LIBS% || goto :err

echo.
echo Built: bin\CopilotHere.dll  bin\CopilotHere.exe
echo Next:  powershell -ExecutionPolicy Bypass -File install.ps1
exit /b 0

:err
echo BUILD FAILED
exit /b 1
