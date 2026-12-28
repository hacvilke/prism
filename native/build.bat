@echo off
rem ---------------------------------------------------------------------------
rem  PRISM - Windows build.  Needs no dependencies beyond a C compiler.
rem
rem    build.bat            pick the best compiler on PATH
rem    build.bat msvc       force MSVC (run from a Developer Command Prompt)
rem    build.bat gcc        force gcc/clang (MSYS2, mingw-w64, w64devkit)
rem    build.bat check
rem    build.bat clean
rem ---------------------------------------------------------------------------
setlocal
set SRC=app.c main.c util.c lexer.c parser.c mesh.c optimize.c render.c png.c deflate.c
set SRC=%SRC% runtime.c term.c win_key.c update.c tui.c
set OUT=prism.exe

if /i "%~1"=="check" goto :check

if /i "%~1"=="clean" (
    if exist %OUT% del %OUT%
    if exist *.obj del *.obj
    echo cleaned
    goto :eof
)

if /i "%~1"=="msvc"  goto :msvc
if /i "%~1"=="gcc"   goto :gcc
if /i "%~1"=="clang" goto :gcc

where cl >nul 2>nul   && goto :msvc
where gcc >nul 2>nul  && goto :gcc
where clang >nul 2>nul && goto :gcc
echo [prism] no compiler found.
echo         - Visual Studio: open "x64 Native Tools Command Prompt" and run build.bat msvc
echo         - MSYS2 / w64devkit / mingw-w64: run build.bat gcc
exit /b 1

:msvc
echo [prism] MSVC
cl /nologo /O2 /W4 /std:c11 /utf-8 /MT /D_CRT_SECURE_NO_WARNINGS /Fe:%OUT% %SRC%
if errorlevel 1 goto :fail
del *.obj >nul 2>nul
goto :ok

:gcc
echo [prism] gcc / clang
gcc -std=c99 -O2 -Wall -Wextra -static -static-libgcc -o %OUT% %SRC%
if errorlevel 1 goto :fail
goto :ok

:check
if not exist %OUT% (
    echo [prism] build it first: build.bat
    exit /b 1
)
rem  %TEMP% is always set on Windows, but not in a stripped-down CI shell
if not defined TEMP set TEMP=.
rem  examples live in the repo root, one level up from native\
set EX=..\examples
if not exist "%EX%\*.prism" set EX=examples
if not exist "%EX%\*.prism" (
    echo [prism] cannot find examples\*.prism
    echo         run build.bat check from the native\ directory
    exit /b 1
)
echo [prism] parsing every example in %EX%
for %%f in (%EX%\*.prism) do (
    %OUT% check %%f || exit /b 1
)
echo [prism] running 04_cleanup.prism
%OUT% run %EX%\04_cleanup.prism >"%TEMP%\prism_check.txt" || exit /b 1
findstr /C:"flipped 284 tris" "%TEMP%\prism_check.txt" >nul || (echo [prism] orient did not flip 284 tris & exit /b 1)
findstr /C:"gem: 90 verts / 176 tris" "%TEMP%\prism_check.txt" >nul || (echo [prism] final gem numbers wrong & exit /b 1)
findstr /C:"volume 4.047" "%TEMP%\prism_check.txt" >nul || (echo [prism] volume wrong & exit /b 1)
echo [prism] dumping a UI frame
if not exist "%TEMP%\prism_frames" mkdir "%TEMP%\prism_frames"
%OUT% ui --dump "%TEMP%\prism_frames\check.txt" --size 80x24 --file %EX%\01_sphere.prism || exit /b 1
findstr /B /C:"PRISMFRAME 1" "%TEMP%\prism_frames\check.txt" >nul || (echo [prism] frame dump is not a frame & exit /b 1)
echo [prism] all checks passed
exit /b 0

:ok
echo.
echo [prism] built %OUT%
echo [prism] try:  prism.exe ui ..\examples\01_sphere.prism
exit /b 0

:fail
echo.
echo [prism] build failed
exit /b 1
