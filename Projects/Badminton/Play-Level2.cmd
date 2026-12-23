@echo off
setlocal
set "demo=%~dp0..\..\Bin\Release-x64\Demo.exe"
if not exist "%demo%" (
    echo Build the Demo target in Release x64 first. See README.md.
    pause
    exit /b 1
)
"%demo%" --project "%~dp0Badminton.steerproj" --scene level2
if errorlevel 1 pause
