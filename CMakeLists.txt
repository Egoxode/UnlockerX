# Alternative to build.bat with the same three programs and the same options:
#   cmake -B build\cmake -S .
#   cmake --build build\cmake --config Release
# gives build\cmake\Release\UnlockerX.exe (build.bat: build\UnlockerX.exe),
# build\cmake\preview\Release\UnlockerX.exe (build\preview\UnlockerX.exe) and
# build\cmake\Release\test_find.exe (build\test_find.exe, only with tests\).
cmake_minimum_required(VERSION 3.20)
project(UnlockerX LANGUAGES CXX RC)

if(NOT MSVC)
    message(FATAL_ERROR "UnlockerX builds with MSVC (Visual Studio Build Tools 2022).")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(CORE_SOURCES
    src/ActionFlow.cpp src/LockFinder.cpp src/Unlocker.cpp src/FileActions.cpp
    src/ShellIntegration.cpp src/strings.cpp src/util.cpp src/ntapi.cpp)
set(APP_SOURCES
    src/main.cpp src/theme.cpp src/Unelevated.cpp ${CORE_SOURCES} src/app.rc)

# Options every program gets, as in build.bat.
function(unlockerx_common target)
    target_compile_definitions(${target} PRIVATE
        UNICODE _UNICODE WIN32 _WINDOWS WINVER=0x0A00 _WIN32_WINNT=0x0A00)
    # /utf-8: sources are UTF-8; without it the Russian strings come out
    # garbled.
    target_compile_options(${target} PRIVATE
        $<$<COMPILE_LANGUAGE:CXX>:/W3 /EHsc /utf-8>)
    # Static CRT for a dependency-free single exe.
    set_property(TARGET ${target} PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded")
endfunction()

# The GUI program. Its manifest comes from app.rc, so the linker must not add
# one of its own (two manifest resources do not link). DLLs only from
# System32 (elevated exe, DLL planting; see build.bat).
function(unlockerx_app target)
    unlockerx_common(${target})
    # Control Flow Guard and CET shadow stack (release audit, finding 16).
    target_compile_options(${target} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:/guard:cf>)
    target_link_options(${target} PRIVATE /GUARD:CF /CETCOMPAT)
    target_link_options(${target} PRIVATE /MANIFEST:NO /DEPENDENTLOADFLAG:0x800
        /DELAYLOAD:dwmapi.dll /DELAYLOAD:uxtheme.dll /DELAYLOAD:rstrtmgr.dll
        /DELAYLOAD:userenv.dll)
    target_link_libraries(${target} PRIVATE
        comctl32 shell32 advapi32 user32 gdi32 ole32 rstrtmgr dwmapi uxtheme
        userenv delayimp)
endfunction()

# build.bat: the release program, asks for administrator rights.
add_executable(UnlockerX WIN32 ${APP_SOURCES})
unlockerx_app(UnlockerX)

# build.bat preview: unelevated, with the test switches (UNLOCKERX_THEME,
# UNLOCKERX_SCAN_DELAY); the define reaches app.rc too (preview.manifest).
add_executable(UnlockerXPreview WIN32 ${APP_SOURCES})
unlockerx_app(UnlockerXPreview)
target_compile_definitions(UnlockerXPreview PRIVATE UNLOCKERX_PREVIEW)
set_target_properties(UnlockerXPreview PROPERTIES
    OUTPUT_NAME UnlockerX
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/preview)

# build.bat test: the console harness for tests\run_tests.ps1, with the hooks
# it uses to stage races. The published sources have no tests\.
if(EXISTS ${CMAKE_SOURCE_DIR}/tests/test_find.cpp)
    add_executable(test_find tests/test_find.cpp src/theme.cpp ${CORE_SOURCES})
    unlockerx_common(test_find)
    target_compile_definitions(test_find PRIVATE UNLOCKERX_TEST_HOOKS)
    target_link_libraries(test_find PRIVATE advapi32 user32 cldapi gdi32 comctl32 dwmapi uxtheme)
    # No embedded manifest, as from build.bat.
    target_link_options(test_find PRIVATE /MANIFEST:NO)
endif()
