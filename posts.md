# PouyaPlayer 0.1.0 beta: texts to publish

Replace the **[...]** parts before posting. Edit anything that doesn't sound like you.

---

## 1. GitHub release (Releases - Draft a new release)

**Tag:** v0.1.0-beta
**Title:** PouyaPlayer 0.1.0 beta

First public beta of PouyaPlayer, a small audio player for Windows 95 OSR2.5 through
Windows 11. One 316 KB `.exe`, no installer.

**Plays:** FLAC, MP3, OGG Vorbis, WMA, WAV, AIFF/AIFC, AU, MOD/XM/S3M/IT, MIDI,
and M3U/M3U8 playlists.

**Includes:** playlist, shuffle, repeat, volume, keyboard shortcuts, file
associations (with undo), Unicode file names on Windows 2000 and newer.

**Known problems**
- MIDI starts with a delay on Windows 2000 and newer (fine on 98 / ME)
- WMA on Windows 98 / ME needs Windows Media Player 9 or newer
- No AAC / M4A / Opus, no tags, no equalizer yet

Windows may warn about an unsigned program. The full source is in the repository.
Checksum (SHA-256): a81933d65b9a3b6983d68eff45f35088da5caa8a9534b1bd5c39932649638dfd

---

## 2. Reddit (retro Windows communities)

Read each subreddit's rules about self-promotion first, and post a screenshot.

**Title:** I wrote a media player in C that runs on Windows 98 SE and on Windows 11 (one 316 KB exe, looks like WMP 6.4)

**Body:**

I'm a retro Windows fan, and I wanted a modern-ish player that still starts on
Windows 98. So I wrote one in plain C for Visual C++ 6.0.

It plays FLAC, MP3, OGG, WMA, WAV, AIFF, MIDI and MOD/XM/S3M/IT, has a playlist
with shuffle and repeat, and uses Unicode file names on 2000 and newer. It's a
single exe with no installer. I tested it on 95 OSR2.5, NT4, 98, 2000, ME, XP, Vista,
7, 8.1, 10 and 11.

A few honest notes:
- I made it and tested every version myself. Claude (an AI assistant) assisted
  me during development, including with the code.
- It's a beta. MIDI has a delay on newer Windows versions, and there's no AAC yet.
- It's free and the source is public.

Download and source: https://github.com/pouyamo2381/PouyaPlayer

I'd really like to hear how it behaves on real old hardware, and on
Windows versions or sound cards I haven't tried. What breaks?

---

## 3. LinkedIn

I built a media player that runs on Windows 98 and Windows 11 from the same
316 KB file.

PouyaPlayer is written in plain C for Visual C++ 6.0. The hard parts were not
the audio formats but the old platform itself:

- Windows 98 doesn't have many modern Windows functions, so the program loads
  them at run time only where they exist
- Decoding runs in its own thread so slow CPUs don't stutter
- Persian and Russian file names work on newer Windows, while old Windows has
  to be handled differently

Claude, an AI assistant, helped me during development, including with the code.
I did the testing across eleven Windows versions myself and decided what to build.

It's open source: https://github.com/pouyamo2381/PouyaPlayer

#C #Windows98 #OpenSource #RetroComputing
