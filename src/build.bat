@echo off
setlocal enabledelayedexpansion
cd /d "%~dp0"
set CC=gcc
set WINDRES=windres
set SRC=main.c window.c canvas.c glow.c font.c font_dl.c sys.c memopt.c audio.c anim.c countdown.c alarm.c ringplay.c note.c perf.c date.c lunar.c clip.c qrscan.c qrmark.c qrrescue.c notify.c balloon.c tooltip.c settings.c about.c capsuleicon.c tray.c cards.c input.c ui.c dl_engine.c dlui.c update.c update_winhttp.c vendor\lunar_date.c vendor\solar_term.c vendor\quirc.c vendor\decode.c vendor\identify.c vendor\version_db.c
set CFLAGS=-O2 -municode -mwindows -Wall -Wextra -Wno-unused-parameter
set LIBS=-luser32 -lgdi32 -lshell32 -lshlwapi -lole32 -loleaut32 -ladvapi32 -limm32 -lwinmm -lwininet -lwinhttp -lcurl -lcomdlg32 -lm

echo === [1/3] Resource ===
%WINDRES% qisland.rc -O coff -o qisland_res.o
if errorlevel 1 goto fail

echo === [2/3] Compile ===
set OBJS=
for %%f in (%SRC%) do (
    echo   CC  %%f
    %CC% %CFLAGS% -c "%%f" -o "%%~dpnf.o"
    if errorlevel 1 goto fail
    set OBJS=!OBJS! "%%~dpnf.o"
)

echo === [3/3] Link ===
echo   LD  Qisland.exe
%CC% %CFLAGS% %OBJS% qisland_res.o -o Qisland.exe %LIBS%
if errorlevel 1 goto fail

echo.
echo Build OK: Qisland.exe
pause
exit /b 0

:fail
echo.
echo *** BUILD FAILED ***
pause
exit /b 1
