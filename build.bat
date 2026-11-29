@echo off
setlocal
echo Building EdgeDesktop for Windows 11 (x64)...
cmake -S . -B build-msvc -A x64 -DEDGEDESKTOP_BUILD_TESTS=ON
if errorlevel 1 exit /b %errorlevel%
cmake --build build-msvc --config Release --parallel
if errorlevel 1 exit /b %errorlevel%
ctest --test-dir build-msvc -C Release --output-on-failure
if errorlevel 1 exit /b %errorlevel%
echo.
echo Build succeeded! Executable: build-msvc\Release\EdgeDesktop.exe
endlocal
