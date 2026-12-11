@echo off
rem ------------------------------------------------------------------
rem  Builds libxmp-lite.lib (tracker music: MOD, XM, S3M, IT)
rem  with Visual C++ 6.0.
rem
rem  1. Open a command prompt (Start - Run - cmd)
rem  2. Run:  "C:\Program Files\Microsoft Visual Studio\VC98\Bin\VCVARS32.BAT"
rem  3. cd to this folder, then run:  build_xmp.bat
rem ------------------------------------------------------------------
if not exist obj mkdir obj
if exist objs.rsp del objs.rsp

set CF=/c /nologo /O2 /MT /W1 /DLIBXMP_CORE_PLAYER /DLIBXMP_STATIC /DWIN32 /D_USE_MATH_DEFINES /D_CRT_SECURE_NO_WARNINGS /Ixmplite\include\libxmp-lite /Ixmplite\src /Foobj\

cl %CF% xmplite\src\virtual.c xmplite\src\format.c xmplite\src\period.c xmplite\src\player.c xmplite\src\read_event.c xmplite\src\misc.c xmplite\src\dataio.c xmplite\src\lfo.c
if errorlevel 1 goto failed
cl %CF% xmplite\src\scan.c xmplite\src\control.c xmplite\src\filter.c xmplite\src\effects.c xmplite\src\flow.c xmplite\src\mixer.c xmplite\src\mix_all.c xmplite\src\load_helpers.c
if errorlevel 1 goto failed
cl %CF% xmplite\src\load.c xmplite\src\filetype.c xmplite\src\hio.c xmplite\src\smix.c xmplite\src\memio.c xmplite\src\rng.c xmplite\src\win32.c
if errorlevel 1 goto failed
cl %CF% xmplite\src\loaders\common.c xmplite\src\loaders\itsex.c xmplite\src\loaders\sample.c xmplite\src\loaders\xm_load.c xmplite\src\loaders\mod_load.c xmplite\src\loaders\s3m_load.c xmplite\src\loaders\it_load.c
if errorlevel 1 goto failed

for %%f in (obj\*.obj) do echo %%f>>objs.rsp
lib /nologo /OUT:libxmp-lite.lib @objs.rsp
if errorlevel 1 goto failed

copy /Y xmplite\include\libxmp-lite\xmp.h xmp.h >nul
echo.
echo DONE. Created libxmp-lite.lib and xmp.h in this folder.
echo Copy these three files next to pouyaplayer.c:
echo     libxmp-lite.lib   xmp.h   stb_vorbis.c
goto end

:failed
echo.
echo BUILD FAILED. Copy the first error lines above and send them to me.

:end
