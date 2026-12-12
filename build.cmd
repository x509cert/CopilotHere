@echo off
rem Build CopilotHere.dll + CopilotHere.exe with MSVC.
rem Run from an "x64 Native Tools Command Prompt for VS".
setlocal
cd /d "%~dp0" || exit /b 1

set "ANALYZE=0"
if not "%~2"=="" goto :usageError
if "%~1"=="" goto :build
if /I "%~1"=="/analyze" (
    set "ANALYZE=1"
    goto :build
)
if "%~1"=="/?" goto :help
goto :usageError

:build
where cl >nul 2>&1 || (echo cl.exe not found - open a Native Tools Command Prompt for the target architecture. & exit /b 1)

if not exist bin mkdir bin || goto :err
if not exist obj mkdir obj || goto :err

set "CFLAGS=/nologo /W4 /O2 /MT /GS /sdl /guard:cf /Qspectre- /DUNICODE /D_UNICODE"
set "DLL_ANALYSIS="
set "EXE_ANALYSIS="
if "%ANALYZE%"=="1" (
    set "CFLAGS=%CFLAGS% /analyze /analyze:external- /external:anglebrackets /external:W4 /WX"
    set "DLL_ANALYSIS=/analyze:log obj\dll-analysis.xml"
    set "EXE_ANALYSIS=/analyze:log obj\exe-analysis.xml"
)
set LFLAGS=/DYNAMICBASE /NXCOMPAT /HIGHENTROPYVA /guard:cf
if /I "%VSCMD_ARG_TGT_ARCH%"=="x64" set LFLAGS=%LFLAGS% /CETCOMPAT
if /I "%VSCMD_ARG_TGT_ARCH%"=="x86" set LFLAGS=%LFLAGS% /CETCOMPAT
set LIBS=ole32.lib shell32.lib shlwapi.lib advapi32.lib user32.lib userenv.lib uuid.lib

rc /nologo /fo obj\res.res src\res.rc || goto :err

cl %CFLAGS% %DLL_ANALYSIS% /LD src\dll.c src\launch.c /Foobj\ /Febin\CopilotHere.dll ^
   /link %LFLAGS% /DEF:src\CopilotHere.def obj\res.res %LIBS% || goto :err

cl %CFLAGS% %EXE_ANALYSIS% src\launcher.c src\launch.c /Foobj\ /Febin\CopilotHere.exe ^
   /link %LFLAGS% /SUBSYSTEM:WINDOWS obj\res.res %LIBS% || goto :err

echo.
echo Built: bin\CopilotHere.dll  bin\CopilotHere.exe
if "%ANALYZE%"=="1" echo Analysis logs: obj\dll-analysis.xml  obj\exe-analysis.xml
echo Next:  powershell -ExecutionPolicy Bypass -File install.ps1
exit /b 0

:usageError
echo Invalid build option.
call :usage
exit /b 2

:help
call :usage
exit /b 0

:usage
echo Usage: build.cmd [/analyze]
echo   /analyze  Compile with MSVC code analysis and treat all warnings as errors.
exit /b 0

:err
echo BUILD FAILED
exit /b 1
