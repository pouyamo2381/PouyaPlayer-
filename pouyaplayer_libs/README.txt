PouyaPlayer extra libraries
===========================

Contents
  xmplite\        source of libxmp-lite (plays MOD, XM, S3M, IT) - MIT license
  stb_vorbis.c    OGG Vorbis decoder - public domain / MIT
  build_xmp.bat   builds libxmp-lite.lib with Visual C++ 6.0
  LICENSES.txt    license notices

Steps
  1. Unzip this folder anywhere (for example C:\dev\pouyaplayer_libs).
  2. Open a command prompt (Start - Run - cmd) and run
         "C:\Program Files\Microsoft Visual Studio\VC98\Bin\VCVARS32.BAT"
  3. cd to the pouyaplayer_libs folder and run:  build_xmp.bat
     It makes libxmp-lite.lib and xmp.h in the same folder.
  4. Copy  libxmp-lite.lib , xmp.h  and  stb_vorbis.c  into the folder
     that holds pouyaplayer.c (next to dr_flac.h and dr_mp3.h).
  5. In Visual C++, build pouyaplayer.c as before (multithreaded runtime).

If the linker cannot find libxmp-lite.lib, add the file to the project:
Project - Add to Project - Files - libxmp-lite.lib.

If something fails and you just want to build without it, put the line
"/* ... */" around the matching "#define USE_TRACKER" or "#define USE_VORBIS"
near the top of pouyaplayer.c. The player then builds without that format.
