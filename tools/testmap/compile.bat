@echo off
rem Compiles hl2u_testmap.vmf with the Source tools that ship in the HL2 install's bin folder.
rem Usage: compile.bat ["C:\path\to\Half-Life 2"]
rem Output: hl2u_testmap.bsp (LDR + HDR lighting) and logs\*.log next to this script.
setlocal
set "HL2=%~1"
if "%HL2%"=="" set "HL2=C:\Program Files (x86)\Steam\steamapps\common\Half-Life 2"
set "BIN=%HL2%\bin"
set "GAME=%HL2%\hl2"
set "HERE=%~dp0"
set "WORK=%TEMP%\hl2u_testmap_build"
if not exist "%BIN%\vbsp.exe" (echo vbsp.exe not found in "%BIN%" & exit /b 1)
if exist "%WORK%" rmdir /s /q "%WORK%"
mkdir "%WORK%"
if not exist "%HERE%logs" mkdir "%HERE%logs"
copy /y "%HERE%hl2u_testmap.vmf" "%WORK%\" >nul

"%BIN%\vbsp.exe" -game "%GAME%" "%WORK%\hl2u_testmap" > "%HERE%logs\vbsp.log" 2>&1 || goto :fail
"%BIN%\vvis.exe" -game "%GAME%" "%WORK%\hl2u_testmap" > "%HERE%logs\vvis.log" 2>&1 || goto :fail
rem Two vrad passes: LDR lightmaps first, then HDR lightmaps (the bsp keeps both).
"%BIN%\vrad.exe" -ldr -StaticPropLighting -StaticPropPolys -game "%GAME%" "%WORK%\hl2u_testmap" > "%HERE%logs\vrad_ldr.log" 2>&1 || goto :fail
"%BIN%\vrad.exe" -hdr -StaticPropLighting -StaticPropPolys -game "%GAME%" "%WORK%\hl2u_testmap" > "%HERE%logs\vrad_hdr.log" 2>&1 || goto :fail

copy /y "%WORK%\hl2u_testmap.bsp" "%HERE%" >nul
copy /y "%WORK%\hl2u_testmap.log" "%HERE%logs\compile.log" >nul
echo OK: %HERE%hl2u_testmap.bsp
exit /b 0
:fail
echo Compile failed - see "%HERE%logs"
exit /b 1
