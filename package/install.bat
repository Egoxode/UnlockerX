@echo off
rem install.bat - copy UnlockerX to Program Files and add the Explorer menu entry.
rem   install.bat            installs to %ProgramFiles%\UnlockerX
rem   install.bat <folder>   installs to <folder> (tests\install_checks.ps1)
rem Asks for administrator rights once (UAC). Run it again to update.
rem Paths are never echoed inside ( ) blocks: a ")" in them ends the block.
rem ASCII only: cmd reads .bat files in the OEM code page.
setlocal
set "SRC=%~dp0"
set "DEST=%~1"
if not defined DEST set "DEST=%ProgramFiles%\UnlockerX"
if "%DEST:~-1%"=="\" set "DEST=%DEST:~0,-1%"

rem fltmc needs administrator rights: it fails unless elevated.
fltmc >nul 2>&1
if not errorlevel 1 goto :elevated
echo Asking for administrator rights...
set "UX_SELF=%~f0"
set "UX_ARG=%DEST%"
call :elevate
set "RC=%ERRORLEVEL%"
if "%RC%"=="1223" echo Cancelled: administrator rights were not given.
if "%RC%"=="1223" if not defined UNLOCKERX_NOPAUSE pause
exit /b %RC%

:elevated
if not exist "%SRC%UnlockerX.exe" goto :nosource
if /i "%SRC%"=="%DEST%\" goto :register

if not exist "%DEST%\" mkdir "%DEST%" 2>nul
if not exist "%DEST%\" goto :nodest
rem Up to 5 tries a second apart: right after "--register" Explorer or an
rem antivirus may still hold the exe for a moment. A running UnlockerX keeps
rem failing. A refused copy writes nothing, the old exe stays whole.
set "TRIES=0"
:copyexe
copy /y "%SRC%UnlockerX.exe" "%DEST%\UnlockerX.exe" >nul 2>&1
if not errorlevel 1 goto :copied
set /a TRIES+=1
if %TRIES% geq 5 goto :busy
ping -n 2 127.0.0.1 >nul
goto :copyexe
:copied
for %%f in (README.md LICENSE CHANGELOG.md uninstall.bat) do if exist "%SRC%%%f" copy /y "%SRC%%%f" "%DEST%\%%f" >nul

:register
rem Already elevated, so --register asks nothing - unless others could
rem replace the exe there; then it warns and asks, "No" by default.
"%DEST%\UnlockerX.exe" --register
if errorlevel 1 goto :noregister
echo.
echo UnlockerX is installed in:
echo   %DEST%
echo The Explorer menu entry starts it from there.
echo To remove it, run uninstall.bat in that folder.
set "RC=0"
goto :end

:nosource
echo [ERROR] UnlockerX.exe is not next to install.bat.
echo         Extract the whole archive first, then run install.bat from there.
goto :fail

:nodest
echo [ERROR] Could not create the folder:
echo   %DEST%
goto :fail

:busy
echo [ERROR] Could not copy UnlockerX.exe. If UnlockerX is running, close it
echo         and run install.bat again.
goto :fail

:noregister
echo.
echo UnlockerX is copied to:
echo   %DEST%
echo [WARNING] The Explorer menu entry was not added.
set "RC=2"
goto :end

:fail
set "RC=1"
:end
if not defined UNLOCKERX_NOPAUSE pause
exit /b %RC%

rem ---------------------------------------------------------------------------
rem :elevate - run this file again elevated with UX_ARG, wait, return its exit
rem code (1223 if UAC was declined). Paths go through the environment, so
rem quotes and spaces in them need no escaping here. $p.Handle is read first,
rem or ExitCode stays empty in PowerShell 5.1.
:elevate
powershell -NoProfile -ExecutionPolicy Bypass -Command "$q = [char]34; $a = '/c ' + $q + $q + $env:UX_SELF + $q + ' ' + $q + $env:UX_ARG + $q + $q; try { $p = Start-Process -FilePath $env:ComSpec -ArgumentList $a -Verb RunAs -PassThru -ErrorAction Stop; $h = $p.Handle; $p.WaitForExit(); exit $p.ExitCode } catch { exit 1223 }"
exit /b %ERRORLEVEL%
