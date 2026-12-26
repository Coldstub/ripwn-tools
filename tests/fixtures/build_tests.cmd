@echo off
rem tests\build_tests.cmd <analysed Telegram.exe> <vendor Telegram.exe>
rem Builds tests\fixtures\build\dummy_base.exe and dummy_vendor_base.exe from
rem dummy_target.c with clang-cl, then plants the genuine gate functions of
rem each build into stand-ins:
rem   Telegram.exe                  analysed build, faithful gates
rem   Telegram_tampered.exe         analysed build, one byte wrong in the first gate
rem   Telegram_stamp.exe            analysed build, a TimeDateStamp no build has
rem   Telegram_vendor.exe           vendor build, faithful gates
rem   Telegram_vendor_tampered.exe  vendor build, one byte wrong in the first gate
setlocal
set "HERE=%~dp0"
set "OUT=%HERE%build"
if "%~2"=="" (
    echo usage: build_tests.cmd ^<analysed Telegram.exe^> ^<vendor Telegram.exe^>
    exit /b 1
)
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
set "CFLAGS=/nologo /W4 /WX /O2 /MT /TC /std:c11 /D_CRT_SECURE_NO_WARNINGS -fuse-ld=lld"
clang-cl %CFLAGS% /Fo"%OUT%\dummy_target.obj" /Fe"%OUT%\dummy_base.exe" "%HERE%dummy_target.c"
if errorlevel 1 exit /b 1
clang-cl %CFLAGS% /DVENDOR_STANDIN ^
   /Fo"%OUT%\dummy_vendor_target.obj" /Fe"%OUT%\dummy_vendor_base.exe" "%HERE%dummy_target.c"
if errorlevel 1 exit /b 1
python "%HERE%make_dummy.py" --build analysed "%~1" "%OUT%\dummy_base.exe" "%OUT%\Telegram.exe" || exit /b 1
python "%HERE%make_dummy.py" --build analysed "%~1" "%OUT%\dummy_base.exe" "%OUT%\Telegram_tampered.exe" --tamper 0 || exit /b 1
python "%HERE%make_dummy.py" --build analysed "%~1" "%OUT%\dummy_base.exe" "%OUT%\Telegram_stamp.exe" --stamp || exit /b 1
python "%HERE%make_dummy.py" --build vendor "%~2" "%OUT%\dummy_vendor_base.exe" "%OUT%\Telegram_vendor.exe" || exit /b 1
python "%HERE%make_dummy.py" --build vendor "%~2" "%OUT%\dummy_vendor_base.exe" "%OUT%\Telegram_vendor_tampered.exe" --tamper 0 || exit /b 1
exit /b 0
