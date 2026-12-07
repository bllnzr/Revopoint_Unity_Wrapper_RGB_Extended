@echo off
setlocal
cd /d "%~dp0"

where cmake >nul 2>nul
if errorlevel 1 (
    echo ERROR: CMake is not on PATH.
    exit /b 1
)

echo [1/3] Configuring x64 Visual Studio build...
cmake -S native -B native\build_rgb -A x64
if errorlevel 1 exit /b 1

echo [2/3] Building Release DLL...
cmake --build native\build_rgb --config Release
if errorlevel 1 exit /b 1

echo [3/3] Copying Unity DLLs...
if not exist DLL_for_Unity_RGB mkdir DLL_for_Unity_RGB
copy /Y native\build_rgb\Release\RevopointDepthPlugin.dll DLL_for_Unity_RGB\RevopointDepthPlugin.dll >nul
copy /Y native\sdk_bin\3DCamera.dll DLL_for_Unity_RGB\3DCamera.dll >nul

echo.
echo Done. Copy BOTH DLL_for_Unity_RGB DLLs into Assets\Plugins\x86_64\
endlocal
