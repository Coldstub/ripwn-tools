@echo off
rem scripts\build.cmd [output-directory]
rem Builds bin\ripwn.exe for x64 with clang-cl: clang's front end over the
rem MSVC headers and static CRT, linked by lld-link. The binary is the ripwn
rem toolkit; subtools are addressed with --<tag> on the command line. The
rem only subtool today is --tg, the Telegram no-forwards RAM patcher, built
rem from src\tg_noforwards_patch.c (kept under its development filename for
rem history continuity) and src\registry.c.
rem Run from an "x64 Native Tools Command Prompt for VS" (clang-cl reads
rem INCLUDE and LIB from it), or set VCVARS64 to that prompt's vcvars64.bat.
rem Default output directory is <repo-root>\bin so that the compiled exe's
rem runtime registry lookup (<exe-dir>\..\registry) finds <repo-root>\registry.
setlocal
set "HERE=%~dp0"
set "SRC=%HERE%..\src"
set "OUT=%HERE%..\bin"
if not "%~1"=="" set "OUT=%~1"
if not defined VCINSTALLDIR (
    if not defined VCVARS64 (
        echo Run this from an x64 Native Tools Command Prompt, or set VCVARS64.
        exit /b 1
    )
    call "%VCVARS64%" >nul
    if errorlevel 1 exit /b 1
)
where clang-cl >nul 2>nul
if errorlevel 1 (
    echo clang-cl is not on the PATH.
    exit /b 1
)
if not exist "%OUT%" mkdir "%OUT%"
rem -fuse-ld=lld names the linker outright: a Git "link.exe" often sits
rem ahead of the MSVC one on the PATH. clang-cl takes this one with a dash.
clang-cl /nologo /W4 /WX /O2 /MT /TC /std:c11 /D_CRT_SECURE_NO_WARNINGS -fuse-ld=lld ^
   /Fo"%OUT%\\" /Fe"%OUT%\ripwn.exe" ^
   "%SRC%\tg_noforwards_patch.c" "%SRC%\registry.c" /link /SUBSYSTEM:CONSOLE
exit /b %ERRORLEVEL%
