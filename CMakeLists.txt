cmake_minimum_required(VERSION 3.20)
project(EdgeDesktop VERSION 1.1.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Pure cross-platform core logic library (settings, multi-monitor geometry, dwell & touchpad engine)
add_library(edgedesktop_core STATIC
    src/core/settings.cpp
    src/core/monitor_geometry.cpp
    src/core/edge_switch_engine.cpp
)
target_include_directories(edgedesktop_core PUBLIC src)

if(MSVC)
    target_compile_options(edgedesktop_core PRIVATE /W4 /utf-8)
else()
    target_compile_options(edgedesktop_core PRIVATE -Wall -Wextra -Wpedantic)
endif()

# Windows 11 Native GUI Application
if(WIN32)
    enable_language(RC)

    add_executable(EdgeDesktop WIN32
        src/win32/main.cpp
        src/win32/app.cpp
        src/win32/win11_theme.cpp
        src/win32/desktop_switcher.cpp
        src/win32/monitor_locker.cpp
        src/win32/raw_input_tracker.cpp
        src/win32/edge_overlay.cpp
        src/win32/tray_icon.cpp
        src/win32/settings_window.cpp
        resources/app.rc
    )

    target_include_directories(EdgeDesktop PRIVATE src)
    target_compile_definitions(EdgeDesktop PRIVATE
        UNICODE
        _UNICODE
        WINVER=0x0A00
        _WIN32_WINNT=0x0A00
    )

    target_link_libraries(EdgeDesktop PRIVATE
        edgedesktop_core
        user32
        gdi32
        gdiplus
        shell32
        dwmapi
        uxtheme
        hid
        ole32
        advapi32
        comctl32
    )

    if(MSVC)
        target_compile_options(EdgeDesktop PRIVATE /W4 /utf-8)
        set_target_properties(EdgeDesktop PROPERTIES
            LINK_FLAGS "/SUBSYSTEM:WINDOWS /MANIFEST:NO"
        )
    elseif(MINGW)
        target_compile_options(EdgeDesktop PRIVATE -Wall -Wextra -Wpedantic)
        # Fully static C++/GCC/winpthread runtime so EdgeDesktop.exe runs standalone on any Windows 11 PC
        target_link_options(EdgeDesktop PRIVATE
            -municode
            -mwindows
            -static
            -static-libgcc
            -static-libstdc++
        )
    endif()
endif()

# Unit tests (runnable natively on Linux or Windows)
option(EDGEDESKTOP_BUILD_TESTS "Build core unit tests" ON)
if(EDGEDESKTOP_BUILD_TESTS)
    enable_testing()
    add_executable(edgedesktop_tests tests/test_core.cpp)
    target_link_libraries(edgedesktop_tests PRIVATE edgedesktop_core)
    if(MSVC)
        target_compile_options(edgedesktop_tests PRIVATE /W4 /utf-8)
    else()
        target_compile_options(edgedesktop_tests PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    add_test(NAME core_unit_tests COMMAND edgedesktop_tests)
endif()
