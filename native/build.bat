@echo off
rem Builds SWITCHBOARD with MSVC (Visual Studio 2022 or later, "Desktop development with C++").
rem   build.bat            -> native\switchboard.dll (same as "build.bat dll")
rem   build.bat test       -> the DLL, then builds and runs engine_test and plugin_test (exit code 0 when every check passes)
rem   build.bat tests      -> only engine_test and plugin_test, without the DLL
rem   build.bat sim        -> native\build\sw_sim.exe (data, engine and era, no SDK: tools\switchboard.py check/sim)
setlocal EnableDelayedExpansion
cd /d "%~dp0"

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (
    echo No se encuentra vswhere.exe: instala Visual Studio con "Desarrollo para el escritorio con C++".
    exit /b 1
)
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if not defined VSDIR (
    echo Visual Studio no tiene las herramientas de C++ x64 instaladas.
    exit /b 1
)
set "PATH=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer;%PATH%"
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1

if not exist build mkdir build
set FLAGS=/nologo /std:c++latest /EHsc /O2 /MT /W3 /Zc:preprocessor /Zc:__cplusplus /utf-8 /permissive- /D_CRT_SECURE_NO_WARNINGS /DNOMINMAX /Z7 /bigobj /I include /Fobuild\
rem the addon's version, from the manifest, for the "ready" line it logs
set "SBVER=dev"
for /f "tokens=2 delims=:, " %%v in ('findstr /c:"\"version\"" ..\swofty.json') do if "!SBVER!"=="dev" set "SBVER=%%~v"
set FLAGS=%FLAGS% /DSB_VERSION=\"%SBVER%\"

set "WHAT=%~1"
if "%WHAT%"=="" set "WHAT=dll"
set DLL=0
set TESTS=
set SIM=0
if /i "%WHAT%"=="dll" set DLL=1
if /i "%WHAT%"=="test" (
    set DLL=1
    set "TESTS=engine plugin"
)
if /i "%WHAT%"=="tests" set "TESTS=engine plugin"
if /i "%WHAT%"=="sim" set SIM=1
if "%DLL%"=="0" if "%TESTS%"=="" if "%SIM%"=="0" (
    echo build.bat: unknown target "%WHAT%" ^(dll, test, tests, sim^)
    exit /b 1
)

set "SRC= src\era.cpp src\data.cpp src\engine.cpp src\game.cpp src\widget.cpp src\trust.cpp"
if "%DLL%"=="1" set "SRC=!SRC! src\plugin.cpp"
for %%t in (%TESTS%) do set "SRC=!SRC! tests\%%t_test.cpp"
if "%SIM%"=="1" set "SRC=!SRC! src\sim_main.cpp"
cl %FLAGS% /MP /c %SRC% || exit /b 1

if "%DLL%"=="1" (
    link /NOLOGO /DLL build\plugin.obj build\era.obj build\data.obj build\engine.obj build\game.obj build\widget.obj build\trust.obj /OUT:switchboard.dll /IMPLIB:build\switchboard.lib /DEBUG /PDB:build\switchboard.pdb /PDBALTPATH:%%_PDB%% /OPT:REF /OPT:ICF /INCREMENTAL:NO || exit /b 1
    del /q switchboard.exp 2>nul
    echo built %CD%\switchboard.dll
)
if "%SIM%"=="1" (
    link /NOLOGO build\sim_main.obj build\era.obj build\data.obj build\engine.obj /OUT:build\sw_sim.exe || exit /b 1
    echo built %CD%\build\sw_sim.exe
)
for %%t in (%TESTS%) do (
    link /NOLOGO build\%%t_test.obj build\era.obj build\data.obj build\engine.obj build\game.obj build\widget.obj build\trust.obj /OUT:build\%%t_test.exe || exit /b 1
)
for %%t in (%TESTS%) do (
    build\%%t_test.exe || exit /b 1
)
endlocal
exit /b 0
