@echo off
rem Build UnlockerX with the MSVC toolchain (Visual Studio Build Tools 2022).
rem   build.bat           build\UnlockerX.exe          - release, asks for admin
rem   build.bat preview   build\preview\UnlockerX.exe  - unelevated, for UI work
rem   build.bat test      build\test_find.exe          - console harness for tests\
rem   build.bat all       all three (the harness only where tests\ exists)
rem   build.bat dist      release build + build\dist\UnlockerX-<version>-x64.zip
setlocal enabledelayedexpansion

set "MODE=%~1"
if "%MODE%"=="" set "MODE=app"
if /i not "%MODE%"=="app" if /i not "%MODE%"=="preview" if /i not "%MODE%"=="test" if /i not "%MODE%"=="all" if /i not "%MODE%"=="dist" (
  echo [ERROR] Unknown mode "%MODE%". Use: app, preview, test, all or dist.
  exit /b 1
)

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (
  echo [ERROR] vswhere not found. Install Visual Studio Build Tools 2022 with the
  echo         "Desktop development with C++" workload.
  exit /b 1
)

for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSINST=%%i"
if "!VSINST!"=="" (
  echo [ERROR] MSVC C++ tools not found in any VS install.
  exit /b 1
)

call "!VSINST!\VC\Auxiliary\Build\vcvars64.bat" >nul || (
  echo [ERROR] Failed to initialize MSVC environment.
  exit /b 1
)

set "ROOT=%~dp0"
if /i "%MODE%"=="all" (
  call :app app || exit /b 1
  call :app preview || exit /b 1
  if exist "%ROOT%tests\test_find.cpp" (
    call :test || exit /b 1
  )
  exit /b 0
)
if /i "%MODE%"=="test" (
  call :test
  exit /b !ERRORLEVEL!
)
if /i "%MODE%"=="dist" (
  call :app app || exit /b 1
  call :dist
  exit /b !ERRORLEVEL!
)
call :app %MODE%
exit /b %ERRORLEVEL%

rem ---------------------------------------------------------------------------
rem :app app|preview - the GUI program. OUT gets the exe; OBJ the .obj and .res.
:app
set "OUT=%ROOT%build"
set "OBJ=%ROOT%build\obj\app"
set "RCDEF="
set "CLDEF="
if /i "%~1"=="preview" (
  set "OUT=%ROOT%build\preview"
  set "OBJ=%ROOT%build\obj\preview"
  set "RCDEF=/d UNLOCKERX_PREVIEW"
  set "CLDEF=/DUNLOCKERX_PREVIEW"
)
if not exist "%OUT%" mkdir "%OUT%"
if not exist "%OBJ%" mkdir "%OBJ%"

pushd "%ROOT%src"

echo [%~1] Compiling resources...
rc /nologo /i . %RCDEF% /fo "%OBJ%\app.res" app.rc || (popd & exit /b 1)

echo [%~1] Compiling and linking...
rem /utf-8: sources are UTF-8; without it MSVC reads them in the system ANSI
rem code page and the Russian UI strings come out garbled.
rem DLL planting: the exe runs elevated, often from Downloads. Imports that are
rem not KnownDLLs would be searched next to the exe first, so they are taken
rem from System32 only (/DEPENDENTLOADFLAG:0x800 = LOAD_LIBRARY_SEARCH_SYSTEM32)
rem and loaded on first use, after wWinMain restricts the search
rem (SetDefaultDllDirectories).
rem /guard:cf and /CETCOMPAT: Control Flow Guard and CET shadow stack, as
rem expected of an exe that runs elevated (release audit, finding 16).
cl /nologo /std:c++17 /utf-8 /EHsc /O2 /W3 /MT /guard:cf ^
   /DWIN32 /D_WINDOWS /DUNICODE /D_UNICODE ^
   /DWINVER=0x0A00 /D_WIN32_WINNT=0x0A00 %CLDEF% ^
   main.cpp theme.cpp Unelevated.cpp ActionFlow.cpp LockFinder.cpp Unlocker.cpp FileActions.cpp ShellIntegration.cpp strings.cpp util.cpp ntapi.cpp ^
   /Fe:"%OUT%\UnlockerX.exe" /Fo"%OBJ%\\" ^
   /link "%OBJ%\app.res" /SUBSYSTEM:WINDOWS /DEPENDENTLOADFLAG:0x800 /GUARD:CF /CETCOMPAT ^
   /DELAYLOAD:dwmapi.dll /DELAYLOAD:uxtheme.dll /DELAYLOAD:rstrtmgr.dll /DELAYLOAD:userenv.dll delayimp.lib
set "RC=%ERRORLEVEL%"
popd
call :report "%OUT%\UnlockerX.exe"
exit /b %RC%

rem ---------------------------------------------------------------------------
rem :test - console harness tests\test_find.cpp linked with the core, no GUI.
:test
if not exist "%ROOT%tests\test_find.cpp" (
  echo [ERROR] tests\test_find.cpp not found: the published sources have no tests.
  exit /b 1
)
set "OUT=%ROOT%build"
set "OBJ=%ROOT%build\obj\test"
if not exist "%OUT%" mkdir "%OUT%"
if not exist "%OBJ%" mkdir "%OBJ%"

pushd "%ROOT%src"
echo [test] Compiling and linking...
rem UNLOCKERX_TEST_HOOKS: hooks the harness uses to stage races (FileActions.h).
cl /nologo /std:c++17 /utf-8 /EHsc /O2 /W3 /MT /DUNICODE /D_UNICODE ^
   /DWINVER=0x0A00 /D_WIN32_WINNT=0x0A00 /DUNLOCKERX_TEST_HOOKS ^
   ..\tests\test_find.cpp ActionFlow.cpp LockFinder.cpp Unlocker.cpp FileActions.cpp ShellIntegration.cpp strings.cpp util.cpp ntapi.cpp theme.cpp ^
   /Fe:"%OUT%\test_find.exe" /Fo"%OBJ%\\" ^
   /link advapi32.lib user32.lib cldapi.lib gdi32.lib comctl32.lib dwmapi.lib uxtheme.lib
set "RC=%ERRORLEVEL%"
popd
call :report "%OUT%\test_find.exe"
exit /b %RC%

rem ---------------------------------------------------------------------------
rem :dist - the archive users download: one folder with the release exe, the
rem documents and package\install.bat, uninstall.bat. Version from resource.h.
:dist
set "VER="
for /f "tokens=3" %%v in ('findstr /c:"define UNLOCKERX_VERSION_STR" "%ROOT%src\resource.h"') do set "VER=%%~v"
if "!VER!"=="" (
  echo [ERROR] UNLOCKERX_VERSION_STR not found in src\resource.h
  exit /b 1
)
set "NAME=UnlockerX-!VER!-x64"
set "DIST=%ROOT%build\dist"
set "STAGE=%DIST%\!NAME!"
if exist "!STAGE!" rmdir /s /q "!STAGE!"
if exist "%DIST%\!NAME!.zip" del /q "%DIST%\!NAME!.zip"
mkdir "!STAGE!" || exit /b 1
for %%f in (build\UnlockerX.exe README.md LICENSE CHANGELOG.md package\install.bat package\uninstall.bat) do (
  copy /y "%ROOT%%%f" "!STAGE!\" >nul || (
    echo [ERROR] Could not copy %%f
    exit /b 1
  )
)
rem tar.exe of Windows (bsdtar): Compress-Archive of PowerShell 5.1 writes "\"
rem into the entry names, which other unpackers take as part of the name.
"%SystemRoot%\System32\tar.exe" -a -c -f "%DIST%\!NAME!.zip" -C "%DIST%" "!NAME!" || (
  echo [ERROR] Could not make the archive
  exit /b 1
)
echo [OK] Archive: build\dist\!NAME!.zip
exit /b 0

rem ---------------------------------------------------------------------------
:report
if "%RC%"=="0" (
  echo [OK] Built: %~1
) else (
  echo [ERROR] Build failed with exit code %RC%
)
exit /b 0
