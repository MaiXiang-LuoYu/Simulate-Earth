@echo off
setlocal EnableExtensions
cd /d "%~dp0"

echo ============================================
echo   Realtime Earth - Portable Launcher
echo ============================================
echo.

REM Probe common GPU driver locations. If nothing is found we leave
REM VK_ICD_FILENAMES unset so the Vulkan loader uses its own registry config.
set "VK_ICD_FILENAMES="
set "ICD="

for %%F in (
    "%SystemRoot%\System32\nv-vk64.json"
    "%SystemRoot%\System32\amd-vk64.json"
    "%SystemRoot%\System32\intelvk_icd.json"
    "%SystemRoot%\System32\Intel\DCH\intelvk_icd.json"
    "%SystemRoot%\System32\vk_swiftshader_icd.json"
) do if not defined ICD if exist "%%~F" set "ICD=%%~F"

for /d %%D in ("%SystemRoot%\System32\DriverStore\FileRepository\nvaci.inf_amd64_*") do (
    if not defined ICD if exist "%%~D\nv-vk64.json" set "ICD=%%~D\nv-vk64.json"
)
for /d %%D in ("%SystemRoot%\System32\DriverStore\FileRepository\nvamd*.inf_amd64_*") do (
    if not defined ICD if exist "%%~D\amd-vk64.json" set "ICD=%%~D\amd-vk64.json"
)
for /d %%D in ("%SystemRoot%\System32\DriverStore\FileRepository\igdlh64.inf_amd64_*") do (
    if not defined ICD if exist "%%~D\intelvk_icd.json" set "ICD=%%~D\intelvk_icd.json"
)

if defined ICD (
    set "VK_ICD_FILENAMES=%ICD%"
    echo Vulkan ICD: %ICD%
) else (
    echo Vulkan ICD: auto ^(loader default^)
)

echo Starting Realtime Earth...
echo Controls: drag = rotate planet ^| Alt+drag = rotate camera ^| wheel/W/S = zoom ^| ESC = quit
echo.
realtime_earth.exe
if errorlevel 1 (
    echo.
    echo [ERROR] Renderer exited with an error. See README.txt for help.
    pause
)
endlocal
exit /b
