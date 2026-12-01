@echo off
setlocal EnableDelayedExpansion
title Ben 10: Alien Force - PC Recompile Launcher

cd /d "%~dp0.."

:MENU
cls
echo ========================================================
echo   Ben 10: Alien Force (Wii RWTEG9) - PC Recompile
echo ========================================================
echo.

if exist "work\ben10-disc\sys\main.dol" (
    set "DISC_STATUS=[OK] work\ben10-disc siap"
) else if exist "work\ben10-disc\DATA\sys\main.dol" (
    set "DISC_STATUS=[OK] work\ben10-disc siap"
) else (
    set "DISC_STATUS=[BELUM ADA] Ekstrak ISO RWTEG9 ke work\ben10-disc"
)

echo Status Disc : %DISC_STATUS%
echo.
echo Pilih Mode Peluncuran:
echo   [1] Jalankan Game - Vulkan (Default)
echo   [2] Jalankan Game - Direct3D 12 (D3D12)
echo   [3] Jalankan Game - Direct3D 11 (D3D11)
echo   [4] Jalankan Game - Tanpa Audio (D3D12)
echo   [5] Panduan Penempatan / Ekstrak Game Disc
echo   [0] Keluar
echo.
set /p "CHOICE=Pilihan Anda [1-5, 0]: "

if "%CHOICE%"=="1" (
    set "BEN10_BACKEND=VULKAN"
    set "BEN10_AUDIO=1"
    goto LAUNCH
)
if "%CHOICE%"=="2" (
    set "BEN10_BACKEND=D3D12"
    set "BEN10_AUDIO=1"
    goto LAUNCH
)
if "%CHOICE%"=="3" (
    set "BEN10_BACKEND=D3D11"
    set "BEN10_AUDIO=1"
    goto LAUNCH
)
if "%CHOICE%"=="4" (
    set "BEN10_BACKEND=D3D12"
    set "BEN10_AUDIO=0"
    goto LAUNCH
)
if "%CHOICE%"=="5" goto DISC_GUIDE
if "%CHOICE%"=="0" exit /b 0
goto MENU

:LAUNCH
if not exist "outputs\ben10-boot.exe" (
    echo.
    echo [ERROR] outputs\ben10-boot.exe tidak ditemukan.
    echo Jalankan build terlebih dahulu dengan work\test-build.ps1
    pause
    goto MENU
)
echo.
echo Menjalankan ben10-boot.exe (Backend: %BEN10_BACKEND%, Audio: %BEN10_AUDIO%)...
"outputs\ben10-boot.exe"
echo.
pause
goto MENU

:DISC_GUIDE
cls
echo ========================================================
echo   Panduan Penempatan Game Disc (RWTEG9)
echo ========================================================
echo.
echo 1. Siapkan file ISO/WBFS/RVZ Ben 10: Alien Force (USA - RWTEG9) milik Anda.
echo 2. Ekstrak isi disc menggunakan Dolphin Emulator (klik kanan game -^>
echo    Properties -^> Filesystem -^> Extract Entire Disc) atau wit/nodtool.
echo 3. Salin hasil ekstrak ke folder:
echo    %~dp0..\work\ben10-disc\
echo.
echo Pastikan di dalamnya terdapat folder "sys\main.dol" atau "DATA\sys\main.dol".
echo.
pause
goto MENU
