@echo off
rem uninstall.bat - remove the Explorer menu entry and what install.bat copied.
rem   uninstall.bat            removes %ProgramFiles%\UnlockerX
rem   uninstall.bat <folder>   removes <folder> (tests\install_checks.ps1)
rem Deletes only the files install.bat puts there, then the folder if it is
rem empty: never a whole folder, so a wrong path loses nothing else.
rem Paths are never echoed inside ( ) blocks: a ")" in them ends the block.
rem ASCII only: cmd reads .bat files in the OEM code page.
setlocal
set "DIR=%~1"
if not defined DIR set "DIR=%ProgramFiles%\UnlockerX"
if "%DIR:~-1%"=="\" set "DIR=%DIR:~0,-1%"

rem fltmc needs administrator rights: it fails unless elevated.
fltmc >nul 2>&1
if not errorlevel 1 goto :elevated
echo Asking for administrator rights...
set "UX_SELF=%~f0"
set "UX_ARG=%DIR%"
call :elevate
set "RC=%ERRORLEVEL%"
if "%RC%"=="1223" echo Cancelled: administrator rights were not given.
if "%RC%"=="1223" if not defined UNLOCKERX_NOPAUSE pause
exit /b %RC%

:elevated
if not exist "%DIR%\UnlockerX.exe" goto :notthere
rem A running exe cannot be opened for writing: stop before anything changes.
rem A failed redirection does not set ERRORLEVEL, but it does trigger "||".
rem Up to 5 tries a second apart: Explorer or an antivirus may hold the exe
rem for a moment; a running UnlockerX keeps failing.
set "TRIES=0"
:checkfree
2>nul (>>"%DIR%\UnlockerX.exe" call ) && goto :free
set /a TRIES+=1
if %TRIES% geq 5 goto :busy
ping -n 2 127.0.0.1 >nul
goto :checkfree
:free

"%DIR%\UnlockerX.exe" --unregister
if errorlevel 1 goto :noregister
for %%f in (UnlockerX.exe README.md LICENSE CHANGELOG.md) do if exist "%DIR%\%%f" del /f /q "%DIR%\%%f"
if exist "%DIR%\UnlockerX.exe" goto :busy

rem The language chosen in the program's menu, for the account that ran this.
if defined UNLOCKERX_NOPAUSE goto :removed
reg query "HKCU\Software\UnlockerX" >nul 2>&1
if errorlevel 1 goto :removed
choice /c YN /n /m "Also remove the language setting of this account (HKCU\Software\UnlockerX)? [Y/N] "
if errorlevel 2 goto :removed
reg delete "HKCU\Software\UnlockerX" /f >nul

:removed
echo.
echo UnlockerX is removed from:
echo   %DIR%
echo The Explorer menu entry is removed.
if not defined UNLOCKERX_NOPAUSE pause
if /i not "%~dp0"=="%DIR%\" goto :rmdir
rem This file is in the folder: delete it after cmd stops reading it.
(goto) 2>nul & del /f /q "%~f0" & rd "%DIR%" 2>nul
:rmdir
if exist "%DIR%\uninstall.bat" del /f /q "%DIR%\uninstall.bat"
rd "%DIR%" 2>nul
exit /b 0

:notthere
echo [ERROR] UnlockerX is not installed in:
echo   %DIR%
goto :fail

:busy
echo [ERROR] UnlockerX.exe is in use. Close UnlockerX and run uninstall.bat again.
goto :fail

:noregister
echo [ERROR] The Explorer menu entry could not be removed; nothing is deleted.
goto :fail

:fail
if not defined UNLOCKERX_NOPAUSE pause
exit /b 1

rem ---------------------------------------------------------------------------
rem :elevate - run this file again elevated with UX_ARG, wait, return its exit
rem code (1223 if UAC was declined). Paths go through the environment, so
rem quotes and spaces in them need no escaping here. $p.Handle is read first,
rem or ExitCode stays empty in PowerShell 5.1.
:elevate
powershell -NoProfile -ExecutionPolicy Bypass -Command "$q = [char]34; $a = '/c ' + $q + $q + $env:UX_SELF + $q + ' ' + $q + $env:UX_ARG + $q + $q; try { $p = Start-Process -FilePath $env:ComSpec -ArgumentList $a -Verb RunAs -PassThru -ErrorAction Stop; $h = $p.Handle; $p.WaitForExit(); exit $p.ExitCode } catch { exit 1223 }"
exit /b %ERRORLEVEL%
