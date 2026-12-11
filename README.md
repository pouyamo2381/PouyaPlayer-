# PouyaPlayer

A small audio player for Windows, written in plain C for Visual C++ 6.0.
One `.exe` (about 316 KB), no installer, no extra DLLs. It runs on **Windows 95 OSR2.5**
and on everything after it, up to Windows 11, from the same file.

![PouyaPlayer on Windows 98 SE](screenshot.png)

It is a hobby project for people who like old Windows. The window is modelled on
Windows Media Player 6.4.

**Status: 0.1.0 beta.** It works for me on the systems below, but it is young.
Bug reports are very welcome.

## Tested on

Windows 95 OSR2.5, NT4, 98, 2000, ME, XP (RTM to SP3), Vista, 7, 8.1, 10 and 11.

## Formats

| Kind | Formats |
|---|---|
| Lossless / uncompressed | FLAC, WAV (8/16/24/32-bit and float), AIFF / AIFC (uncompressed, u-law, A-law), AU / SND |
| Lossy | MP3, OGG Vorbis, WMA |
| Tracker music | MOD, XM, S3M, IT |
| MIDI | MID, MIDI, RMI |
| Playlists | M3U, M3U8 |

The type is detected from the file's first bytes, not from its name, so a
renamed file still opens.

Not supported yet: AAC / M4A, Opus, APE, WavPack, ADPCM WAV. The player says so
clearly instead of failing silently.

## Features

- Playlist: add many files, drag and drop, next / previous, shuffle, repeat,
  load and save M3U / M3U8
- Seek bar (MP3 seeking is fast even on slow CPUs), volume, mute
- Persian, Russian and other file names on Windows 2000 and newer
- "File types..." in the File menu to open audio files with PouyaPlayer, and to undo it
- Double-clicking a second song plays it in the same window
- Keyboard shortcuts (F1 shows them)

| Key | Action |
|---|---|
| P | Play (again: restart) |
| Space | Play / pause |
| S | Stop |
| B / N | Previous / next |
| Left / Right | Seek 5 seconds |
| Up / Down | Volume |
| R / H | Repeat / shuffle |
| O / A | Open / add |
| Enter / Delete | Play selected / remove |

## Things to know

- **WMA** is decoded by Windows itself. On Windows 98 and ME, install
  Windows Media Player 9 or newer (or the Windows Media Format runtime).
- **Windows 95 / 98 / ME** can only open file names that fit the PC's language
  (a Windows limit). Other names are skipped with a message.
- **MIDI** starts with a delay on newer Windows versions (the NT family). It is
  fine on Windows 98 and ME. A fix is planned.
- **Volume** does not affect MIDI. Some sound drivers change the system's wave
  volume, not just this program.
- "File types..." writes to the registry (current user on Windows 2000 and newer,
  the machine on 98 / ME). The same menu entry undoes it.
- No tags, equalizer or CD playback yet.

## Building

You need Visual C++ 6.0. Put these files in one folder:
`pouyaplayer.c`, `pouyaplayer.rc`, `pouyaplayer.ico`, `dr_flac.h`, `dr_mp3.h`,
`stb_vorbis.c`, `xmp.h` and `libxmp-lite.lib`.

1. Build `libxmp-lite.lib` with `build_xmp.bat` (see `README.txt` in the libs folder).
2. Create a Win32 Application project and add `pouyaplayer.c` and `pouyaplayer.rc`.
3. Project - Settings - C/C++ - Code Generation: **Multithreaded** (Release) and
   **Debug Multithreaded** (Debug).
4. Build the **Release** configuration.

Don't want tracker or OGG support? Remove the matching `#define USE_TRACKER` or
`#define USE_VORBIS` line near the top of the source.

## How it was made

I wrote PouyaPlayer together with an AI assistant (Claude, by Anthropic). I chose
what to build, tested every version on Windows 98 and later and decided what stayed,
and the assistant wrote much of the code. I'm saying this so you know where
it comes from.

## Credits and licenses

- [dr_flac and dr_mp3](https://github.com/mackron/dr_libs) by David Reid (public domain / MIT-0)
- [stb_vorbis](https://github.com/nothings/stb) by Sean Barrett (public domain / MIT)
- [libxmp-lite](https://github.com/libxmp/libxmp) (MIT)

Full notices are in `LICENSES.txt`.

PouyaPlayer itself: **[CHOOSE A LICENSE, e.g. MIT, and add a LICENSE file]**.

Made by **[YOUR NAME]**.
