@echo off
rem Greedy: C99, nothing but Windows. Needs gcc and windres (w64devkit) on PATH, or GREEDY_TOOLCHAIN.
setlocal enabledelayedexpansion
cd /d "%~dp0"

if defined GREEDY_TOOLCHAIN set "PATH=%GREEDY_TOOLCHAIN%;%PATH%"
where gcc >nul 2>nul || (echo gcc not found & exit /b 1)

set "DEFS=-D_WIN32_WINNT=0x0A00 -DWINVER=0x0A00 -DUNICODE -D_UNICODE -DCOBJMACROS -DWIN32_LEAN_AND_MEAN"
rem x86-64-v2 (SSE4.2, POPCNT): Windows 11 24H2 itself does not start without it
set "CFLAGS=-std=c99 -O2 -march=x86-64-v2 -Wall -Wextra -Isrc %DEFS%"
set "LIBS=-luser32 -lgdi32 -ldwmapi -ld3d11 -ldxgi -ldxguid -ldwrite -lmfplat -lmfuuid -lole32 -luuid -lshell32 -lshcore -luxtheme -lpdh -ldbghelp -lversion -lwinmm -lhid"

if not exist build mkdir build
if not exist bin mkdir bin

rem The icon, drawn from the logo by the app's own rasteriser
gcc %CFLAGS% -o build\gr_mkicon.exe tools\gr_mkicon.c src\ui\gr_icons.c src\gfx\gr_svg.c src\gfx\gr_atlas.c src\base\gr_vec.c src\base\gr_map.c || exit /b 1
build\gr_mkicon.exe build\greedy.ico || exit /b 1
windres --include-dir build --include-dir res -O coff -o build\greedy.res res\greedy.rc || exit /b 1

set "SRCS="
rem Everything but the ASIO driver, which is its own DLL
for /r src %%f in (*.c) do if /i not "%%~nf"=="gr_asio_driver" set "SRCS=!SRCS! "%%f""
gcc %CFLAGS% -municode -mwindows -o bin\greedy.exe %SRCS% build\greedy.res %LIBS% || exit /b 1
echo bin\greedy.exe

rem The ASIO driver every bus is: one DLL per architecture, so 64- and 32-bit programs both see the buses
set "DRVSRC=src\asio\gr_asio_driver.c src\asio\gr_resample.c"
set "DRVLIBS=-lole32 -luuid -lshell32 -ladvapi32 -luser32 -static-libgcc -Wl,--kill-at"
gcc %CFLAGS% -shared -o bin\GreedyAsio64.dll %DRVSRC% %DRVLIBS% || exit /b 1
echo bin\GreedyAsio64.dll

rem The buses' bench (tools\gr_busbench.c): the service and the driver end to end, no audio device
set "BASESRC="
for %%f in (src\base\*.c) do set "BASESRC=!BASESRC! "%%f""
gcc %CFLAGS% -Wno-missing-field-initializers -o build\gr_busbench.exe tools\gr_busbench.c src\asio\gr_buses.c !BASESRC! -lole32 -luuid -lshell32 -ladvapi32 -luser32 -ldbghelp -lpdh -lversion || exit /b 1
echo build\gr_busbench.exe
rem What a contained fault does, and what is never contained (tools\gr_faulttest.c)
gcc %CFLAGS% -Wno-missing-field-initializers -o build\gr_faulttest.exe tools\gr_faulttest.c !BASESRC! -lole32 -luuid -lshell32 -ladvapi32 -luser32 -ldbghelp -lpdh -lversion || exit /b 1
echo build\gr_faulttest.exe
rem The latency solver's bench (tools\gr_latbench.c): a production worked by hand, then big graphs timed
gcc %CFLAGS% -o build\gr_latbench.exe tools\gr_latbench.c src\engine\gr_latency.c src\base\gr_clock.c || exit /b 1
echo build\gr_latbench.exe
rem The production model's checks and timings (tools\gr_scenetest.c)
gcc %CFLAGS% -o build\gr_scenetest.exe tools\gr_scenetest.c src\scene\gr_scene.c src\scene\gr_undo.c src\scene\gr_names.c src\scene\gr_animate.c src\scene\gr_proc.c src\scene\gr_expr.c src\scene\gr_arrange.c src\scene\gr_paint.c src\scene\gr_grade.c src\scene\gr_gradeedit.c src\scene\gr_layout.c src\scene\gr_taskedit.c src\dsp\gr_dsp.c src\dsp\gr_fft.c src\dsp\gr_eq.c src\dsp\gr_dyn.c src\dsp\gr_limiter.c src\dsp\gr_loudness.c src\dsp\gr_denoise.c src\dsp\gr_strip.c src\media\gr_colorscope.c src\engine\gr_latency.c !BASESRC! -lole32 -luuid -lshell32 -ladvapi32 -luser32 -ldbghelp -lpdh -lversion || exit /b 1
echo build\gr_scenetest.exe
rem Vector fills, strokes and text outlines against references worked out another way, and timed (tools\gr_rastertest.c)
gcc %CFLAGS% -o build\gr_rastertest.exe tools\gr_rastertest.c src\gfx\gr_raster.c src\gfx\gr_textpath.c !BASESRC! -ldwrite -lole32 -luuid -lshell32 -ladvapi32 -luser32 -ldbghelp -lpdh -lversion || exit /b 1
echo build\gr_rastertest.exe
rem Design elements drawn on the card: coverage, strokes, paints, blending, clipping, styles and text checked pixel by pixel, and timed (tools\gr_designtest.c)
gcc %CFLAGS% -o build\gr_designtest.exe tools\gr_designtest.c src\gfx\gr_design.c src\gfx\gr_raster.c src\gfx\gr_textpath.c src\gfx\gr_shader.c src\gfx\gr_device.c src\scene\gr_scene.c src\scene\gr_names.c src\scene\gr_animate.c src\scene\gr_proc.c src\scene\gr_expr.c src\scene\gr_grade.c src\scene\gr_gradeedit.c src\scene\gr_layout.c src\scene\gr_taskedit.c src\dsp\gr_dsp.c src\dsp\gr_fft.c src\dsp\gr_eq.c src\dsp\gr_dyn.c src\dsp\gr_limiter.c src\dsp\gr_loudness.c src\dsp\gr_denoise.c src\dsp\gr_strip.c src\media\gr_colorscope.c src\engine\gr_latency.c !BASESRC! -ld3d11 -ldxgi -ldxguid -ldwrite -lole32 -luuid -lshell32 -ladvapi32 -luser32 -ldbghelp -lpdh -lversion || exit /b 1
echo build\gr_designtest.exe
rem The grade pass on the card against the same grade in memory, and its timings (tools\gr_gradetest.c)
gcc %CFLAGS% -o build\gr_gradetest.exe tools\gr_gradetest.c src\gfx\gr_gradepass.c src\gfx\gr_shader.c src\gfx\gr_device.c src\scene\gr_grade.c !BASESRC! -ld3d11 -ldxgi -ldxguid -lole32 -luuid -lshell32 -ladvapi32 -luser32 -ldbghelp -lpdh -lversion || exit /b 1
echo build\gr_gradetest.exe
rem The audio processors' checks against theory and their timings (tools\gr_dsptest.c)
gcc %CFLAGS% -o build\gr_dsptest.exe tools\gr_dsptest.c src\dsp\gr_dsp.c src\dsp\gr_fft.c src\dsp\gr_eq.c src\dsp\gr_dyn.c src\dsp\gr_limiter.c src\dsp\gr_loudness.c src\dsp\gr_denoise.c src\dsp\gr_strip.c src\dsp\gr_asrc.c src\media\gr_scope.c src\media\gr_fxmon.c src\base\gr_clock.c || exit /b 1
echo build\gr_dsptest.exe
rem The mixer's checks with every clock simulated, no audio device, and its timings (tools\gr_mixtest.c)
gcc %CFLAGS% -o build\gr_mixtest.exe tools\gr_mixtest.c src\engine\gr_mixer.c src\dsp\gr_dsp.c src\dsp\gr_fft.c src\dsp\gr_eq.c src\dsp\gr_dyn.c src\dsp\gr_limiter.c src\dsp\gr_loudness.c src\dsp\gr_denoise.c src\dsp\gr_strip.c src\dsp\gr_asrc.c src\base\gr_clock.c src\base\gr_mclock.c || exit /b 1
echo build\gr_mixtest.exe
rem The mixer's device engine with no device opened: its own clock, a sound file in (tools\gr_mixiotest.c)
gcc %CFLAGS% -o build\gr_mixiotest.exe tools\gr_mixiotest.c src\engine\gr_mixio.c src\engine\gr_mixer.c src\media\gr_audiopeek.c src\media\gr_audiofile.c src\media\gr_soundread.c src\media\gr_scope.c src\dsp\gr_dsp.c src\dsp\gr_fft.c src\dsp\gr_eq.c src\dsp\gr_dyn.c src\dsp\gr_limiter.c src\dsp\gr_loudness.c src\dsp\gr_denoise.c src\dsp\gr_strip.c src\dsp\gr_asrc.c !BASESRC! -lole32 -luuid -lshell32 -ladvapi32 -luser32 -ldbghelp -lpdh -lversion -lmfplat -lmfreadwrite -lmfuuid || exit /b 1
echo build\gr_mixiotest.exe
where i686-w64-mingw32-gcc >nul 2>nul || (echo i686-w64-mingw32-gcc not found: no 32-bit driver & exit /b 0)
i686-w64-mingw32-gcc -std=c99 -O2 -march=pentium4 -msse2 -mfpmath=sse -Wall -Wextra -Isrc %DEFS% -shared -o bin\GreedyAsio32.dll %DRVSRC% %DRVLIBS% || exit /b 1
echo bin\GreedyAsio32.dll
