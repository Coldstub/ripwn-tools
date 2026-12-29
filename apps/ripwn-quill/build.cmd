@echo off
rem apps\ripwn-quill\build.cmd [output-directory]
rem Builds bin\ripwn-quill.exe for x64 with clang-cl. Sibling binary to
rem bin\ripwn.exe; shares the install bin directory but not a line of code
rem with the main CLI. Default output is <repo-root>\bin so a release stage
rem finds both binaries in the same place.
rem Run from an "x64 Native Tools Command Prompt for VS", or set VCVARS64.
setlocal
set "HERE=%~dp0"
set "SRC=%HERE%src"
set "OUT=%HERE%..\..\bin"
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
rem -fuse-ld=lld pins the LLVM linker; a Git distribution's link.exe often
rem sits ahead of MSVC's on the PATH. ws2_32.lib is the winsock2 import lib.
clang-cl /nologo /W4 /WX /O2 /MT /TC /std:c11 ^
    /D_CRT_SECURE_NO_WARNINGS /DWIN32_LEAN_AND_MEAN /DNOMINMAX ^
    -fuse-ld=lld ^
    /Fo"%OUT%\\" /Fe"%OUT%\ripwn-quill.exe" ^
    "%SRC%\quill.c" ws2_32.lib /link /SUBSYSTEM:CONSOLE
exit /b %ERRORLEVEL%
