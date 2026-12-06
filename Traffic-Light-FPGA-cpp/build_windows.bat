@echo off
rem Builds the camera programs on Windows into camera\bin\  (sender.exe, test_sender.exe, windows_smoke_test.exe, ...).
rem Needs: CMake, a C++ compiler (Visual Studio Build Tools, or MinGW) and OpenCV. See docs\WINDOWS.md.
rem If CMake cannot find OpenCV:   build_windows.bat -DOpenCV_DIR=C:\opencv\build
cd /d "%~dp0"
cmake -S camera -B camera\build -DCMAKE_BUILD_TYPE=Release %*
if errorlevel 1 goto failed
cmake --build camera\build --config Release
if errorlevel 1 goto failed
echo.
echo Built: camera\bin\sender.exe  (try: camera\bin\windows_smoke_test.exe, then camera\bin\test_sender.exe)
exit /b 0
:failed
echo.
echo Build failed. See docs\WINDOWS.md (OpenCV and CMake setup).
exit /b 1
