@echo off
setlocal
set "ROOT=%~dp0"
set "EXE="

if exist "%ROOT%ac5.exe" set "EXE=%ROOT%ac5.exe"
if not defined EXE if exist "%ROOT%build\gcc\ac5.exe" set "EXE=%ROOT%build\gcc\ac5.exe"
if not defined EXE (
    echo Could not find ac5.exe next to play.bat or in build\gcc\.
    echo Build the project first, or copy play.bat next to ac5.exe.
    pause
    exit /b 1
)

for %%I in ("%EXE%") do set "EXEDIR=%%~dpI"
if not exist "%EXEDIR%SDL3.dll" if exist "C:\msys64\ucrt64\bin\SDL3.dll" (
    set "PATH=C:\msys64\ucrt64\bin;%PATH%"
)

if "%~1"=="" (
    "%EXE%"
) else (
    "%EXE%" --disc "%~1" %2 %3 %4 %5 %6 %7 %8 %9
)

if errorlevel 1 (
    echo.
    echo ac5.exe exited with an error (%ERRORLEVEL%).
    pause
)
