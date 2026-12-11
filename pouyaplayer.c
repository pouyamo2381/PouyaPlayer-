#ifndef _MT
#error Use the multithreaded runtime: Project Settings - C/C++ - Code Generation - Use run-time library = Multithreaded
#endif

#define USE_VORBIS     /* OGG Vorbis: needs stb_vorbis.c */
#define USE_TRACKER    /* MOD/XM/S3M/IT: needs xmp.h + libxmp-lite.lib */

#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <mmsystem.h>
#include <process.h>
#include <objbase.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#pragma comment(lib, "winmm.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "advapi32.lib")

#define DR_FLAC_IMPLEMENTATION
#define DR_FLAC_NO_SIMD
#define DR_FLAC_NO_OGG
#include "dr_flac.h"

#define DR_MP3_IMPLEMENTATION
#define DR_MP3_NO_SIMD
#include "dr_mp3.h"

#ifdef USE_VORBIS
#include "stb_vorbis.c"
#endif

#ifdef USE_TRACKER
#define LIBXMP_STATIC
#include "xmp.h"
#pragma comment(lib, "libxmp-lite.lib")
#endif

#define ID_OPEN   101
#define ID_PLAY   102
#define ID_STOP   103
#define ID_SEEK   104
#define ID_TIMER  1
#define ID_PREV   105
#define ID_NEXT   106
#define ID_ADD    107
#define ID_REMOVE 108
#define ID_CLEAR  109
#define ID_LIST   110
#define ID_SHUF   111
#define ID_REP    112
#define ID_LOAD   113
#define ID_SAVE   114
#define ID_PAUSE  115
#define ID_VOL    116
#define ID_TYPES  117
#define ID_HELP_K 118
#define ID_MUTE   119
#define ID_REW    120
#define ID_FF     121
#define ID_EXIT   122
#define ID_ABOUT  123
#define WM_APP_PLAY (WM_APP + 3)
#define COPY_FILE   0x504C4159UL
#define WM_APP_NEXT (WM_APP + 2)
#define MAXLIST  5000
#define DLGCHARS 32768    /* room for the names picked in one dialog */

#define WM_APP_DATA (WM_APP + 1)

#define MP3_SEEKPTS 1000  /* seek points per MP3 */
#define NBUF     4        /* waveOut buffers in flight   */
#define NCHUNK   16       /* decoded chunks waiting      */
#define CHUNKMS  200      /* length of one chunk, in ms  */

enum { SRC_NONE, SRC_PCM, SRC_FLAC, SRC_MP3, SRC_OGG, SRC_MCI, SRC_MOD, SRC_WMA };

typedef struct {
    BYTE *data;
    DWORD frames;
} Chunk;

static HWND g_wnd, g_seek, g_name, g_time, g_btnPlay, g_list;
static WCHAR *g_items[MAXLIST];       /* full paths */
static int g_count, g_cur = -1;
static char g_played[MAXLIST];        /* shuffle: already heard */
static int g_hist[MAXLIST], g_nHist;  /* shuffle: the way back */
static HWND g_shuf, g_rep, g_vol, g_status;
static HBRUSH g_black;
static int g_volume = 100, g_volSet;  /* percent; untouched until you move it */
static int g_softVol;                 /* 1 = the driver has no volume control */
static int g_repMode;                 /* 0 = off, 1 = all, 2 = one */
static WCHAR g_nowPath[MAX_PATH];     /* the loaded file, for Repeat: One */
static int g_quiet;                   /* no message boxes while skipping */
static WPARAM g_session;              /* tells an old "song ended" apart */

/* ----- waveOut side (main thread only) ----- */
static HWAVEOUT g_wo;
static WAVEHDR g_whdr[NBUF];
static char *g_wbufs[NBUF];
static int g_wfree[NBUF];
static int g_pending;                 /* waveOut buffers currently playing */

/* ----- current source ----- */
static int g_src;
static HANDLE g_wavFile = INVALID_HANDLE_VALUE;
static DWORD g_wavStart;
static drflac *g_flac;
static drmp3 g_mp3;
static drmp3_seek_point *g_mp3Seek;
#ifdef USE_VORBIS
static stb_vorbis *g_ogg;
#endif
static UINT g_mciDev;
static WAVEFORMATEX g_fmt;

/* Positions are in "units": frames for audio, milliseconds for MIDI. */
static DWORD g_totalFrames;
static DWORD g_pos;                   /* where to resume when not playing */
static DWORD g_base;                  /* unit where this waveOut session began */

static int g_loaded, g_playing, g_paused, g_dragging;

/* ----- decoder thread shared state (protected by g_cs) ----- */
static CRITICAL_SECTION g_cs;
static HANDLE g_thread;
static Chunk g_chunks[NCHUNK];
static DWORD g_chunkFrames;
static int g_qRead, g_qWrite, g_qCount;
static volatile int g_active;         /* decoder may work */
static volatile int g_busy;           /* decoder is touching the source */
static volatile int g_quit;
static volatile int g_eof;
static volatile DWORD g_gen;          /* bumped on every (re)start or seek */
static volatile DWORD g_reqFrame;
static DWORD g_decPos;                /* only used by the decoder thread */

/* ---------- source handling ---------- */

static DWORD UnitsPerSec(void)
{
    return g_src == SRC_MCI ? 1000 : g_fmt.nSamplesPerSec;
}

/* ---------- Unicode file names ---------- */

/* Windows 2000/XP/Vista/7/11 can open any file name, Persian and Russian
   included. Windows 98/ME can only open names that fit the PC's own language
   (its "code page"): Windows itself has no way to open the others.
   The Unicode calls below are loaded at run time and used only on the NT
   family, so PouyaPlayer still starts on 98/ME, which lack some of them. */

typedef HANDLE  (WINAPI *PFN_CreateFileW)(const WCHAR *, DWORD, DWORD, LPSECURITY_ATTRIBUTES,
                                          DWORD, DWORD, HANDLE);
typedef ATOM    (WINAPI *PFN_RegisterClassW)(const WNDCLASSW *);
typedef HWND    (WINAPI *PFN_CreateWindowExW)(DWORD, const WCHAR *, const WCHAR *, DWORD,
                                              int, int, int, int, HWND, HMENU, HINSTANCE, void *);
typedef LRESULT (WINAPI *PFN_DefWindowProcW)(HWND, UINT, WPARAM, LPARAM);
typedef BOOL    (WINAPI *PFN_SetWindowTextW)(HWND, const WCHAR *);
typedef BOOL    (WINAPI *PFN_GetOpenFileNameW)(OPENFILENAMEW *);
typedef UINT    (WINAPI *PFN_DragQueryFileW)(HDROP, UINT, WCHAR *, UINT);
typedef WCHAR * (WINAPI *PFN_GetCommandLineW)(void);
typedef DWORD   (WINAPI *PFN_mciSendCommandW)(UINT, UINT, DWORD, DWORD);

typedef LRESULT (WINAPI *PFN_SendMessageW)(HWND, UINT, WPARAM, LPARAM);
static PFN_SendMessageW pSendMessageW;
static PFN_GetOpenFileNameW pGetSaveFileNameW;   /* same shape as Open */
static int g_nt;                          /* 1 = Windows NT family: Unicode available */
static PFN_CreateFileW      pCreateFileW;
static PFN_RegisterClassW   pRegisterClassW;
static PFN_CreateWindowExW  pCreateWindowExW;
static PFN_DefWindowProcW   pDefWindowProcW;
static PFN_SetWindowTextW   pSetWindowTextW;
static PFN_GetOpenFileNameW pGetOpenFileNameW;
static PFN_DragQueryFileW   pDragQueryFileW;
static PFN_GetCommandLineW  pGetCommandLineW;
static PFN_mciSendCommandW  pMciSendCommandW;

static void InitUnicode(void)
{
    HMODULE k, u, c, s, m;

    g_nt = (GetVersion() & 0x80000000UL) == 0;     /* high bit set = Windows 9x */
    if (!g_nt) return;
    k = GetModuleHandle("kernel32.dll");
    u = GetModuleHandle("user32.dll");
    c = GetModuleHandle("comdlg32.dll");
    s = GetModuleHandle("shell32.dll");
    m = GetModuleHandle("winmm.dll");
    if (!k || !u || !c || !s || !m) { g_nt = 0; return; }
    pCreateFileW      = (PFN_CreateFileW)GetProcAddress(k, "CreateFileW");
    pGetCommandLineW  = (PFN_GetCommandLineW)GetProcAddress(k, "GetCommandLineW");
    pRegisterClassW   = (PFN_RegisterClassW)GetProcAddress(u, "RegisterClassW");
    pCreateWindowExW  = (PFN_CreateWindowExW)GetProcAddress(u, "CreateWindowExW");
    pDefWindowProcW   = (PFN_DefWindowProcW)GetProcAddress(u, "DefWindowProcW");
    pSetWindowTextW   = (PFN_SetWindowTextW)GetProcAddress(u, "SetWindowTextW");
    pGetOpenFileNameW = (PFN_GetOpenFileNameW)GetProcAddress(c, "GetOpenFileNameW");
    pDragQueryFileW   = (PFN_DragQueryFileW)GetProcAddress(s, "DragQueryFileW");
    pMciSendCommandW  = (PFN_mciSendCommandW)GetProcAddress(m, "mciSendCommandW");
    pSendMessageW     = (PFN_SendMessageW)GetProcAddress(u, "SendMessageW");
    pGetSaveFileNameW = (PFN_GetOpenFileNameW)GetProcAddress(c, "GetSaveFileNameW");
    if (!pGetSaveFileNameW || !pSendMessageW || !pCreateFileW || !pGetCommandLineW || !pRegisterClassW || !pCreateWindowExW ||
        !pDefWindowProcW || !pSetWindowTextW || !pGetOpenFileNameW ||
        !pDragQueryFileW || !pMciSendCommandW)
        g_nt = 0;                             /* something is missing: stay with ANSI */
}

/* 1 if every character fits the system code page */
static int WideToAnsi(const WCHAR *w, char *a, int cap)
{
    BOOL lossy = FALSE;
    int n = WideCharToMultiByte(CP_ACP, 0, w, -1, a, cap, NULL, &lossy);
    return n > 0 && !lossy;
}

static void AnsiToWide(const char *a, WCHAR *w, int cap)
{
    if (!MultiByteToWideChar(CP_ACP, 0, a, -1, w, cap)) w[0] = 0;
}

/* open a file for reading by its (wide) name */
static HANDLE OpenRead(const WCHAR *wpath)
{
    char a[MAX_PATH];
    if (g_nt)
        return pCreateFileW(wpath, GENERIC_READ, FILE_SHARE_READ, NULL,
                            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (!WideToAnsi(wpath, a, sizeof(a))) return INVALID_HANDLE_VALUE;
    return CreateFile(a, GENERIC_READ, FILE_SHARE_READ, NULL,
                      OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
}

/* a whole file mapped into memory (only the parts being used are loaded) */
typedef struct {
    HANDLE hFile, hMap;
    BYTE *data;
    DWORD size;
} FileMap;

static FileMap g_map;

static void UnmapFile(FileMap *m)
{
    if (m->data) UnmapViewOfFile(m->data);
    if (m->hMap) CloseHandle(m->hMap);
    if (m->hFile && m->hFile != INVALID_HANDLE_VALUE) CloseHandle(m->hFile);
    memset(m, 0, sizeof(*m));
}

static int MapFile(const WCHAR *wpath, FileMap *m)
{
    memset(m, 0, sizeof(*m));
    m->hFile = OpenRead(wpath);
    if (m->hFile == INVALID_HANDLE_VALUE) {
        m->hFile = NULL;
        return 0;
    }
    m->size = GetFileSize(m->hFile, NULL);
    if (m->size == 0 || m->size == 0xFFFFFFFF) goto fail;
    m->hMap = CreateFileMapping(m->hFile, NULL, PAGE_READONLY, 0, 0, NULL);
    if (!m->hMap) goto fail;
    m->data = (BYTE *)MapViewOfFile(m->hMap, FILE_MAP_READ, 0, 0, 0);
    if (!m->data) goto fail;
    return 1;

fail:
    UnmapFile(m);
    return 0;
}

/* file name pieces and a case-insensitive extension test */
static const WCHAR *WBase(const WCHAR *p)
{
    const WCHAR *b = p, *q;
    for (q = p; *q; q++)
        if (*q == L'\\' || *q == L'/') b = q + 1;
    return b;
}

static const WCHAR *WExt(const WCHAR *p)
{
    const WCHAR *e = NULL, *q;
    for (q = WBase(p); *q; q++)
        if (*q == L'.') e = q;
    return e;
}

static int WExtEq(const WCHAR *ext, const char *lit)
{
    for (; *lit; lit++, ext++) {
        WCHAR c = *ext;
        if (c >= L'A' && c <= L'Z') c = (WCHAR)(c + 32);
        if (c != (WCHAR)(unsigned char)*lit) return 0;
    }
    return *ext == 0;
}

/* put text on a control; on NT it can be any language */
static void SetText(HWND h, const WCHAR *w)
{
    char a[1024];
    if (g_nt) {
        pSetWindowTextW(h, w);
        return;
    }
    if (!WideCharToMultiByte(CP_ACP, 0, w, -1, a, sizeof(a), NULL, NULL)) a[0] = 0;
    SetWindowText(h, a);
}

/* label = file name (any language) + an ASCII tail such as "  [FLAC 44100 Hz]" */
static void MakeLabel(WCHAR *dst, int cap, const WCHAR *name, const char *tail)
{
    int n = 0, i;
    while (name[n] && n < cap - 120) {
        dst[n] = name[n];
        n++;
    }
    for (i = 0; tail[i] && n < cap - 1; i++)
        dst[n++] = (WCHAR)(unsigned char)tail[i];
    dst[n] = 0;
}

/* the file name from the command line ("Open with...", file associations) */
static int ParseCmdW(const WCHAR *cl, WCHAR *out, int cap)
{
    const WCHAR *s = cl;
    int n = 0;
    if (*s == L'"') {                          /* the program name, quoted */
        s++;
        while (*s && *s != L'"') s++;
        if (*s) s++;
    } else {
        while (*s && *s != L' ') s++;
    }
    while (*s == L' ') s++;
    if (*s == L'"') {
        s++;
        while (*s && *s != L'"' && n < cap - 1) out[n++] = *s++;
    } else {
        while (*s && n < cap - 1) out[n++] = *s++;
    }
    out[n] = 0;
    return n > 0;
}

static void CloseWma(void);
#ifdef USE_TRACKER
static void CloseModule(void);
#endif

static void CloseSource(void)
{
    if (g_wavFile != INVALID_HANDLE_VALUE) {
        CloseHandle(g_wavFile);
        g_wavFile = INVALID_HANDLE_VALUE;
    }
    if (g_flac) {
        drflac_close(g_flac);
        g_flac = NULL;
    }
    if (g_src == SRC_MP3)
        drmp3_uninit(&g_mp3);
    if (g_mp3Seek) {
        free(g_mp3Seek);
        g_mp3Seek = NULL;
    }
#ifdef USE_VORBIS
    if (g_ogg) {
        stb_vorbis_close(g_ogg);
        g_ogg = NULL;
    }
#endif
    if (g_mciDev) {
        mciSendCommand(g_mciDev, MCI_CLOSE, 0, 0);
        g_mciDev = 0;
    }
    CloseWma();
#ifdef USE_TRACKER
    CloseModule();
#endif
    UnmapFile(&g_map);
    g_src = SRC_NONE;
    g_loaded = 0;
    g_totalFrames = 0;
}

static void SetFmt16(DWORD ch, DWORD rate)
{
    memset(&g_fmt, 0, sizeof(g_fmt));
    g_fmt.wFormatTag      = WAVE_FORMAT_PCM;
    g_fmt.nChannels       = (WORD)ch;
    g_fmt.nSamplesPerSec  = rate;
    g_fmt.wBitsPerSample  = 16;
    g_fmt.nBlockAlign     = (WORD)(ch * 2);
    g_fmt.nAvgBytesPerSec = rate * ch * 2;
    g_fmt.cbSize          = 0;
}

static int ReadExact(HANDLE h, void *p, DWORD n)
{
    DWORD rd;
    return ReadFile(h, p, n, &rd, NULL) && rd == n;
}

/* ---------- uncompressed audio: WAV, AIFF, AU ---------- */

/* How the samples are stored in the file. Everything is converted to 16-bit
   before it reaches the sound card, so any file plays on any Windows. */
enum { ENC_U8, ENC_S8, ENC_S16LE, ENC_S16BE, ENC_S24LE, ENC_S24BE,
       ENC_S32LE, ENC_S32BE, ENC_F32LE, ENC_F32BE, ENC_MULAW, ENC_ALAW };

static int g_pcmEnc;
static DWORD g_srcBlock;               /* bytes per frame in the file */
static BYTE *g_pcmTmp;                 /* raw bytes read from the file */

static DWORD BeW(const BYTE *p) { return ((DWORD)p[0] << 8) | p[1]; }
static DWORD BeD(const BYTE *p)
{
    return ((DWORD)p[0] << 24) | ((DWORD)p[1] << 16) | ((DWORD)p[2] << 8) | p[3];
}
static DWORD LeD(const BYTE *p)
{
    return ((DWORD)p[3] << 24) | ((DWORD)p[2] << 16) | ((DWORD)p[1] << 8) | p[0];
}

static short MuLaw(BYTE u)
{
    int t;
    u = (BYTE)~u;
    t = (((u & 0x0F) << 3) + 0x84) << ((u & 0x70) >> 4);
    return (short)((u & 0x80) ? (0x84 - t) : (t - 0x84));
}

static short ALaw(BYTE a)
{
    int t, seg;
    a = (BYTE)(a ^ 0x55);
    t = (a & 0x0F) << 4;
    seg = (a & 0x70) >> 4;
    if (seg == 0) {
        t += 8;
    } else {
        t += 0x108;
        t <<= seg - 1;
    }
    return (short)((a & 0x80) ? t : -t);
}

static short FloatToS16(DWORD bits)
{
    float f, x;
    memcpy(&f, &bits, 4);
    x = f * 32768.0f;
    if (x > 32767.0f) x = 32767.0f;
    if (x < -32768.0f) x = -32768.0f;
    return (short)x;
}

/* n = number of samples (frames * channels) */
static void ConvertToS16(short *d, const BYTE *s, DWORD n, int enc)
{
    DWORD i;
    switch (enc) {
    case ENC_U8:
        for (i = 0; i < n; i++) d[i] = (short)(((int)s[i] - 128) << 8);
        break;
    case ENC_S8:
        for (i = 0; i < n; i++) d[i] = (short)((signed char)s[i] << 8);
        break;
    case ENC_S16LE:
        for (i = 0; i < n; i++) d[i] = (short)(s[2 * i] | (s[2 * i + 1] << 8));
        break;
    case ENC_S16BE:
        for (i = 0; i < n; i++) d[i] = (short)((s[2 * i] << 8) | s[2 * i + 1]);
        break;
    case ENC_S24LE:
        for (i = 0; i < n; i++) d[i] = (short)(s[3 * i + 1] | (s[3 * i + 2] << 8));
        break;
    case ENC_S24BE:
        for (i = 0; i < n; i++) d[i] = (short)((s[3 * i] << 8) | s[3 * i + 1]);
        break;
    case ENC_S32LE:
        for (i = 0; i < n; i++) d[i] = (short)(s[4 * i + 2] | (s[4 * i + 3] << 8));
        break;
    case ENC_S32BE:
        for (i = 0; i < n; i++) d[i] = (short)((s[4 * i] << 8) | s[4 * i + 1]);
        break;
    case ENC_F32LE:
        for (i = 0; i < n; i++) d[i] = FloatToS16(LeD(s + 4 * i));
        break;
    case ENC_F32BE:
        for (i = 0; i < n; i++) d[i] = FloatToS16(BeD(s + 4 * i));
        break;
    case ENC_MULAW:
        for (i = 0; i < n; i++) d[i] = MuLaw(s[i]);
        break;
    case ENC_ALAW:
        for (i = 0; i < n; i++) d[i] = ALaw(s[i]);
        break;
    }
}

/* container: bytes per sample in the file. Returns -1 if unsupported. */
static int EncFor(int isFloat, int container, int big, int signed8)
{
    if (isFloat) return container == 4 ? (big ? ENC_F32BE : ENC_F32LE) : -1;
    switch (container) {
    case 1: return signed8 ? ENC_S8 : ENC_U8;
    case 2: return big ? ENC_S16BE : ENC_S16LE;
    case 3: return big ? ENC_S24BE : ENC_S24LE;
    case 4: return big ? ENC_S32BE : ENC_S32LE;
    }
    return -1;
}

/* takes over the file handle on success */
static int SetPcmSource(HANDLE h, DWORD start, DWORD dataBytes, int enc,
                        DWORD bytesPerSample, DWORD ch, DWORD rate)
{
    if (enc < 0 || ch < 1 || ch > 2 || rate < 1000 || rate > 400000)
        return 0;
    SetFmt16(ch, rate);
    g_pcmEnc = enc;
    g_srcBlock = bytesPerSample * ch;
    g_totalFrames = dataBytes / g_srcBlock;
    if (g_totalFrames == 0) return 0;
    g_wavFile = h;
    g_wavStart = start;
    g_src = SRC_PCM;
    return 1;
}

static int OpenWav(const WCHAR *wpath)
{
    HANDLE h;
    BYTE hdr[12], ck[8], fb[40];
    DWORD len, fsize, start, dlen, take, ch = 0, rate = 0, block = 0, container;
    int haveFmt = 0, tag = 0;

    h = OpenRead(wpath);
    if (h == INVALID_HANDLE_VALUE) return 0;
    fsize = GetFileSize(h, NULL);

    if (!ReadExact(h, hdr, 12) ||
        memcmp(hdr, "RIFF", 4) != 0 || memcmp(hdr + 8, "WAVE", 4) != 0)
        goto fail;

    for (;;) {
        if (!ReadExact(h, ck, 8)) goto fail;
        len = LeD(ck + 4);

        if (memcmp(ck, "fmt ", 4) == 0 && len >= 16) {
            take = len;
            if (take > sizeof(fb)) take = sizeof(fb);
            memset(fb, 0, sizeof(fb));
            if (!ReadExact(h, fb, take)) goto fail;
            if (len > take) SetFilePointer(h, (LONG)(len - take), NULL, FILE_CURRENT);
            if (len & 1) SetFilePointer(h, 1, NULL, FILE_CURRENT);
            tag = (int)(fb[0] | (fb[1] << 8));
            if (tag == 0xFFFE && len >= 26)       /* WAVE_FORMAT_EXTENSIBLE */
                tag = (int)(fb[24] | (fb[25] << 8));
            if (tag != 1 && tag != 3) goto fail;  /* PCM or float only */
            ch = (DWORD)(fb[2] | (fb[3] << 8));
            rate = LeD(fb + 4);
            block = (DWORD)(fb[12] | (fb[13] << 8));
            if (ch < 1 || ch > 2 || block == 0 || block % ch != 0) goto fail;
            haveFmt = 1;
        } else if (memcmp(ck, "data", 4) == 0 && haveFmt) {
            start = SetFilePointer(h, 0, NULL, FILE_CURRENT);
            dlen = len;
            if (start > fsize) goto fail;
            if (dlen > fsize - start) dlen = fsize - start;
            container = block / ch;
            if (SetPcmSource(h, start, dlen,
                             EncFor(tag == 3, (int)container, 0, 0),
                             container, ch, rate))
                return 1;
            goto fail;
        } else {
            SetFilePointer(h, (LONG)(len + (len & 1)), NULL, FILE_CURRENT);
        }
    }

fail:
    CloseHandle(h);
    return 0;
}

/* 80-bit IEEE extended number (AIFF sample rate) to an integer */
static DWORD AiffRate(const BYTE *b)
{
    int expon = (int)(((b[0] & 0x7F) << 8) | b[1]) - 16383;
    DWORD hi = BeD(b + 2);
    int shift = 31 - expon;
    if (shift < 0 || shift > 31) return 0;
    return hi >> shift;
}

static int OpenAiff(const WCHAR *wpath)
{
    HANDLE h;
    BYTE hdr[12], ck[8], cb[32];
    DWORD len, fsize, take, pos, ssndStart = 0, ssndLen = 0, ssndOff;
    DWORD ch = 0, rate = 0, container = 0;
    int haveComm = 0, haveSsnd = 0, isC, bits = 0, enc = -1;

    h = OpenRead(wpath);
    if (h == INVALID_HANDLE_VALUE) return 0;
    fsize = GetFileSize(h, NULL);

    if (!ReadExact(h, hdr, 12) || memcmp(hdr, "FORM", 4) != 0 ||
        (memcmp(hdr + 8, "AIFF", 4) != 0 && memcmp(hdr + 8, "AIFC", 4) != 0))
        goto fail;
    isC = (memcmp(hdr + 8, "AIFC", 4) == 0);

    while (!(haveComm && haveSsnd)) {
        if (!ReadExact(h, ck, 8)) goto fail;
        len = BeD(ck + 4);
        pos = SetFilePointer(h, 0, NULL, FILE_CURRENT);   /* start of chunk data */

        if (memcmp(ck, "COMM", 4) == 0 && len >= 18) {
            take = len < sizeof(cb) ? len : (DWORD)sizeof(cb);
            memset(cb, 0, sizeof(cb));
            if (!ReadExact(h, cb, take)) goto fail;
            ch = BeW(cb);
            bits = (int)BeW(cb + 6);
            rate = AiffRate(cb + 8);
            container = (DWORD)((bits + 7) / 8);
            if (!isC || memcmp(cb + 18, "NONE", 4) == 0 || memcmp(cb + 18, "twos", 4) == 0)
                enc = EncFor(0, (int)container, 1, 1);
            else if (memcmp(cb + 18, "sowt", 4) == 0)
                enc = EncFor(0, (int)container, 0, 1);
            else if (memcmp(cb + 18, "fl32", 4) == 0 || memcmp(cb + 18, "FL32", 4) == 0) {
                enc = ENC_F32BE; container = 4;
            } else if (memcmp(cb + 18, "ulaw", 4) == 0 || memcmp(cb + 18, "ULAW", 4) == 0) {
                enc = ENC_MULAW; container = 1;
            } else if (memcmp(cb + 18, "alaw", 4) == 0 || memcmp(cb + 18, "ALAW", 4) == 0) {
                enc = ENC_ALAW; container = 1;
            } else
                goto fail;                    /* compressed AIFC: not supported */
            haveComm = 1;
        } else if (memcmp(ck, "SSND", 4) == 0 && len >= 8) {
            if (!ReadExact(h, cb, 8)) goto fail;
            ssndOff = BeD(cb);
            ssndStart = pos + 8 + ssndOff;
            ssndLen = (len >= 8 + ssndOff) ? len - 8 - ssndOff : 0;
            haveSsnd = 1;
        }
        SetFilePointer(h, (LONG)(pos + len + (len & 1)), NULL, FILE_BEGIN);
    }

    if (ssndStart > fsize) goto fail;
    if (ssndLen > fsize - ssndStart) ssndLen = fsize - ssndStart;
    if (SetPcmSource(h, ssndStart, ssndLen, enc, container, ch, rate))
        return 1;

fail:
    CloseHandle(h);
    return 0;
}

static int OpenAu(const WCHAR *wpath)
{
    HANDLE h;
    BYTE hd[24];
    DWORD off, dsize, enc, rate, ch, fsize, dlen;
    int e = -1;
    DWORD container = 1;

    h = OpenRead(wpath);
    if (h == INVALID_HANDLE_VALUE) return 0;
    fsize = GetFileSize(h, NULL);

    if (!ReadExact(h, hd, 24) || memcmp(hd, ".snd", 4) != 0) goto fail;
    off = BeD(hd + 4);
    dsize = BeD(hd + 8);
    enc = BeD(hd + 12);
    rate = BeD(hd + 16);
    ch = BeD(hd + 20);

    switch (enc) {
    case 1:  e = ENC_MULAW; container = 1; break;
    case 2:  e = ENC_S8;    container = 1; break;
    case 3:  e = ENC_S16BE; container = 2; break;
    case 4:  e = ENC_S24BE; container = 3; break;
    case 5:  e = ENC_S32BE; container = 4; break;
    case 6:  e = ENC_F32BE; container = 4; break;
    case 27: e = ENC_ALAW;  container = 1; break;
    default: goto fail;
    }
    if (off < 24 || off > fsize) goto fail;
    dlen = dsize;
    if (dsize == 0xFFFFFFFF || dsize > fsize - off) dlen = fsize - off;
    if (SetPcmSource(h, off, dlen, e, container, ch, rate))
        return 1;

fail:
    CloseHandle(h);
    return 0;
}

/* decoder thread: read and convert up to 'frames' frames */
static DWORD ReadPcm(BYTE *out, DWORD frames)
{
    DWORD got, n;
    if (!ReadFile(g_wavFile, g_pcmTmp, frames * g_srcBlock, &got, NULL))
        return 0;
    n = got / g_srcBlock;
    ConvertToS16((short *)out, g_pcmTmp, n * g_fmt.nChannels, g_pcmEnc);
    return n;
}

static void SeekPcm(DWORD frame)
{
    SetFilePointer(g_wavFile, (LONG)(g_wavStart + frame * g_srcBlock),
                   NULL, FILE_BEGIN);
}

static int OpenFlac(const WCHAR *wpath)
{
    /* If your dr_flac.h is an older version and complains about the number
       of arguments, remove the ", NULL" below. */
    if (!MapFile(wpath, &g_map)) return 0;
    g_flac = drflac_open_memory(g_map.data, g_map.size, NULL);
    if (!g_flac) {
        UnmapFile(&g_map);
        return 0;
    }
    if (g_flac->channels > 2 || g_flac->totalPCMFrameCount == 0) {
        drflac_close(g_flac);
        g_flac = NULL;
        UnmapFile(&g_map);
        return 0;
    }
    SetFmt16(g_flac->channels, g_flac->sampleRate);
    g_totalFrames = (DWORD)g_flac->totalPCMFrameCount;
    g_src = SRC_FLAC;
    return 1;
}

/* ---------- fast MP3 frame index ---------- */

/* dr_mp3 builds its own seek table by walking the file with very careful (and
   slow) frame checks. This walker only reads the 4-byte frame headers, which
   is much faster on old CPUs. It gives the exact length and a seek table. */

typedef struct {
    HANDLE h;
    DWORD start, len;
    BYTE buf[65536];
} FileWin;

static int WinGet(FileWin *w, DWORD pos, BYTE *out, DWORD n)
{
    DWORD rd = 0;
    if (pos < w->start || pos + n > w->start + w->len) {
        SetFilePointer(w->h, (LONG)pos, NULL, FILE_BEGIN);
        if (!ReadFile(w->h, w->buf, sizeof(w->buf), &rd, NULL)) rd = 0;
        w->start = pos;
        w->len = rd;
        if (rd < n) return 0;
    }
    memcpy(out, w->buf + (pos - w->start), n);
    return 1;
}

static const WORD g_br1[16] = {0,32,40,48,56,64,80,96,112,128,160,192,224,256,320,0};
static const WORD g_br2[16] = {0,8,16,24,32,40,48,56,64,80,96,112,128,144,160,0};
static const WORD g_sr1[4]  = {44100,48000,32000,0};

/* length in bytes of the Layer III frame described by header b, or 0 */
static DWORD Mp3FrameLen(const BYTE *b, DWORD *pSpf)
{
    int ver, br, sr, pad;
    DWORD rate;

    if (b[0] != 0xFF || (b[1] & 0xE0) != 0xE0) return 0;
    ver = (b[1] >> 3) & 3;                    /* 3 = MPEG1, 2 = MPEG2, 0 = MPEG2.5 */
    if (ver == 1) return 0;
    if (((b[1] >> 1) & 3) != 1) return 0;     /* Layer III only */
    br = b[2] >> 4;
    sr = (b[2] >> 2) & 3;
    if (br == 0 || br == 15 || sr == 3) return 0;
    pad = (b[2] >> 1) & 1;
    rate = g_sr1[sr];
    if (ver == 3) {
        *pSpf = 1152;
        return 144000UL * g_br1[br] / rate + pad;
    }
    rate = (ver == 2) ? rate / 2 : rate / 4;
    *pSpf = 576;
    return 72000UL * g_br2[br] / rate + pad;
}

/* is there a real frame at pos? (this frame and the next header must look right) */
static DWORD Mp3FrameAt(FileWin *w, DWORD pos, DWORD fsize, DWORD *pSpf)
{
    BYTE h[4];
    DWORD len, spf2;

    if (!WinGet(w, pos, h, 4)) return 0;
    len = Mp3FrameLen(h, pSpf);
    if (len == 0 || pos + len > fsize) return 0;
    if (pos + len + 4 <= fsize) {
        if (!WinGet(w, pos + len, h, 4) || Mp3FrameLen(h, &spf2) == 0) return 0;
    }
    return len;
}

/* Returns the number of seek points written to pts (0 = failed, use the slow
   dr_mp3 way instead). *pTotal receives the length in PCM frames. */
static drmp3_uint32 BuildMp3Index(const WCHAR *wpath, drmp3_seek_point *pts,
                                  drmp3_uint32 maxPts, DWORD *pTotal)
{
    FileWin *w;
    BYTE hb[48];
    DWORD fsize, pos, p, len, spf = 0, spf2 = 0, nFrames = 0, cap = 0;
    DWORD *fpos = NULL, *np;
    DWORD k, j, f, first;
    drmp3_uint32 count = 0;
    int ver, chan, crc, side;

    w = (FileWin *)malloc(sizeof(FileWin));
    if (!w) return 0;
    w->start = 0;
    w->len = 0;
    w->h = OpenRead(wpath);
    if (w->h == INVALID_HANDLE_VALUE) {
        free(w);
        return 0;
    }
    fsize = GetFileSize(w->h, NULL);
    if (fsize == 0xFFFFFFFF || fsize < 1024) goto done;

    /* skip an ID3v2 tag at the start */
    pos = 0;
    if (WinGet(w, 0, hb, 10) && memcmp(hb, "ID3", 3) == 0) {
        pos = 10 + ((((DWORD)hb[6] & 0x7F) << 21) | (((DWORD)hb[7] & 0x7F) << 14) |
                    (((DWORD)hb[8] & 0x7F) << 7)  |  ((DWORD)hb[9] & 0x7F));
        if (hb[5] & 0x10) pos += 10;              /* footer */
    }

    /* find the first real frame */
    len = 0;
    for (p = pos; p < pos + 65536 && p + 4 < fsize; p++) {
        len = Mp3FrameAt(w, p, fsize, &spf);
        if (len) break;
    }
    if (!len) goto done;
    pos = p;

    /* a Xing / Info / VBRI frame is a header, not audio: skip it */
    if (WinGet(w, pos, hb, 48)) {
        ver = (hb[1] >> 3) & 3;
        chan = (hb[3] >> 6) & 3;
        crc = (hb[1] & 1) ? 0 : 2;
        side = (ver == 3) ? (chan == 3 ? 17 : 32) : (chan == 3 ? 9 : 17);
        if (memcmp(hb + 4 + crc + side, "Xing", 4) == 0 ||
            memcmp(hb + 4 + crc + side, "Info", 4) == 0 ||
            memcmp(hb + 36, "VBRI", 4) == 0)
            pos += len;
    }

    /* walk every frame, remembering where it starts */
    while (pos + 4 <= fsize) {
        len = Mp3FrameAt(w, pos, fsize, &spf2);
        if (!len) {                               /* damaged spot: try to re-sync */
            for (p = pos + 1; p < pos + 8192 && p + 4 < fsize; p++) {
                len = Mp3FrameAt(w, p, fsize, &spf2);
                if (len) break;
            }
            if (!len) break;                      /* trailing tag or end of audio */
            pos = p;
        }
        if (nFrames == cap) {
            cap += 4096;
            np = (DWORD *)realloc(fpos, cap * sizeof(DWORD));
            if (!np) goto done;
            fpos = np;
        }
        fpos[nFrames++] = pos;
        pos += len;
    }
    if (nFrames < 4) goto done;

    /* one seek point per slice of the song; like dr_mp3, start 16 frames early
       so the decoder has time to settle before the target */
    k = maxPts;
    if (k > nFrames - 1) k = nFrames - 1;
    for (j = 0; j < k; j++) {
        f = (DWORD)(((unsigned __int64)(j + 1) * nFrames) / (k + 1));
        first = (f >= 16) ? f - 16 : 0;
        pts[j].seekPosInBytes     = fpos[first];
        pts[j].pcmFrameIndex      = (drmp3_uint64)f * spf;
        pts[j].mp3FramesToDiscard = (drmp3_uint16)(f - first);
        pts[j].pcmFramesToDiscard = 0;
    }
    count = (drmp3_uint32)k;
    *pTotal = nFrames * spf;

done:
    if (fpos) free(fpos);
    CloseHandle(w->h);
    free(w);
    return count;
}

static int OpenMp3(const WCHAR *wpath)
{
    drmp3_uint64 total;
    drmp3_uint32 n = 0;
    DWORD walkTotal = 0;

    if (!MapFile(wpath, &g_map)) return 0;
    if (!drmp3_init_memory(&g_mp3, g_map.data, g_map.size, NULL)) {
        UnmapFile(&g_map);
        return 0;
    }
    if (g_mp3.channels > 2) {
        drmp3_uninit(&g_mp3);
        UnmapFile(&g_map);
        return 0;
    }

    /* fast frame index: exact length + seek table without decoding anything */
    g_mp3Seek = (drmp3_seek_point *)malloc(sizeof(drmp3_seek_point) * MP3_SEEKPTS);
    if (g_mp3Seek)
        n = BuildMp3Index(wpath, g_mp3Seek, MP3_SEEKPTS, &walkTotal);

    if (n > 0) {
        drmp3_bind_seek_table(&g_mp3, n, g_mp3Seek);
        total = walkTotal;
    } else {
        /* unusual file (Layer II, free format...): use the slow dr_mp3 way */
        if (g_mp3Seek) {
            free(g_mp3Seek);
            g_mp3Seek = NULL;
        }
        total = drmp3_get_pcm_frame_count(&g_mp3);
        drmp3_seek_to_pcm_frame(&g_mp3, 0);
    }

    if (total == 0) {
        drmp3_uninit(&g_mp3);
        if (g_mp3Seek) {
            free(g_mp3Seek);
            g_mp3Seek = NULL;
        }
        UnmapFile(&g_map);
        return 0;
    }

    SetFmt16(g_mp3.channels, g_mp3.sampleRate);
    g_totalFrames = (DWORD)total;
    g_src = SRC_MP3;
    return 1;
}

#ifdef USE_VORBIS
static int OpenOgg(const WCHAR *wpath)
{
    int err = 0;
    stb_vorbis_info info;
    unsigned int total;

    if (!MapFile(wpath, &g_map)) return 0;
    g_ogg = stb_vorbis_open_memory(g_map.data, (int)g_map.size, &err, NULL);
    if (!g_ogg) {
        UnmapFile(&g_map);
        return 0;
    }
    info = stb_vorbis_get_info(g_ogg);
    total = stb_vorbis_stream_length_in_samples(g_ogg);
    if (info.channels > 2 || info.channels < 1 || total == 0) {
        stb_vorbis_close(g_ogg);
        g_ogg = NULL;
        UnmapFile(&g_map);
        return 0;
    }
    SetFmt16((DWORD)info.channels, (DWORD)info.sample_rate);
    g_totalFrames = (DWORD)total;
    g_src = SRC_OGG;
    return 1;
}
#endif

/* MIDI (device "sequencer") and WMA (device "MPEGVideo") play through the
   Windows MCI system; Windows itself does the decoding and the sound output.
   For WMA several MCI routes are tried, because Windows versions differ. */

static char g_mciErr[700];           /* what Windows said, for the message box */
static int g_mciGuessLen;            /* Windows could not tell the length */
static const char *g_mciHow = "";    /* which route worked */

static void AddMciErr(const char *route, DWORD err)
{
    char text[200];
    size_t used = strlen(g_mciErr);
    text[0] = 0;
    mciGetErrorString(err, text, sizeof(text));
    if (used < sizeof(g_mciErr) - 260)
        sprintf(g_mciErr + used, "%s: error %lu - %s\n", route,
                (unsigned long)err, text);
}

static int MciTryOpen(const WCHAR *wpath, const char *devType, DWORD *pErr)
{
    DWORD flags = MCI_OPEN_ELEMENT, err;

    if (g_nt) {
        MCI_OPEN_PARMSW opw;
        WCHAR wtype[40];
        memset(&opw, 0, sizeof(opw));
        opw.lpstrElementName = wpath;
        if (devType) {
            AnsiToWide(devType, wtype, 40);
            opw.lpstrDeviceType = wtype;
            flags |= MCI_OPEN_TYPE;
        }
        err = pMciSendCommandW(0, MCI_OPEN, flags, (DWORD)&opw);
        *pErr = err;
        if (err != 0) return 0;
        g_mciDev = opw.wDeviceID;
        return 1;
    } else {
        MCI_OPEN_PARMS op;
        char a[MAX_PATH];
        if (!WideToAnsi(wpath, a, sizeof(a))) {
            *pErr = MCIERR_FILE_NOT_FOUND;
            return 0;
        }
        memset(&op, 0, sizeof(op));
        op.lpstrElementName = a;
        if (devType) {
            op.lpstrDeviceType = devType;
            flags |= MCI_OPEN_TYPE;
        }
        err = mciSendCommand(0, MCI_OPEN, flags, (DWORD)&op);
        *pErr = err;
        if (err != 0) return 0;
        g_mciDev = op.wDeviceID;
        return 1;
    }
}

static int OpenMci(const WCHAR *wpath, const char *devType)
{
    MCI_SET_PARMS setp;
    MCI_STATUS_PARMS sp;
    DWORD err = 0;
    int isMidi = (strcmp(devType, "sequencer") == 0);
    int opened;

    g_mciErr[0] = 0;
    g_mciGuessLen = 0;
    g_mciHow = devType;

    opened = MciTryOpen(wpath, devType, &err);
    if (!opened) AddMciErr(devType, err);
    if (!opened && !isMidi) {
        g_mciHow = "MPEGVideo2";
        opened = MciTryOpen(wpath, "MPEGVideo2", &err);
        if (!opened) AddMciErr("MPEGVideo2", err);
    }
    if (!opened && !isMidi) {
        g_mciHow = "automatic";            /* let Windows choose by file type */
        opened = MciTryOpen(wpath, NULL, &err);
        if (!opened) AddMciErr("automatic", err);
    }
    if (!opened) return 0;

    memset(&setp, 0, sizeof(setp));
    setp.dwTimeFormat = MCI_FORMAT_MILLISECONDS;
    mciSendCommand(g_mciDev, MCI_SET, MCI_SET_TIME_FORMAT, (DWORD)&setp);

    memset(&sp, 0, sizeof(sp));
    sp.dwItem = MCI_STATUS_LENGTH;
    err = mciSendCommand(g_mciDev, MCI_STATUS, MCI_STATUS_ITEM, (DWORD)&sp);
    if (err == 0 && sp.dwReturn > 0) {
        g_totalFrames = (DWORD)sp.dwReturn;          /* milliseconds */
    } else if (!isMidi) {
        /* Windows opened the file but cannot say how long it is: play anyway */
        g_totalFrames = 600000UL;                    /* guess: 10 minutes */
        g_mciGuessLen = 1;
    } else {
        AddMciErr("song length", err);
        mciSendCommand(g_mciDev, MCI_CLOSE, 0, 0);
        g_mciDev = 0;
        return 0;
    }
    g_src = SRC_MCI;
    return 1;
}

/* ---------- WMA through the Windows Media Format runtime ---------- */

/* This is the engine Windows Media Player itself uses (wmvcore.dll), so a WMA
   that plays in the Player plays here too, and it hands us plain PCM audio.
   Visual C++ 6 has no headers for it, so the few COM calls we need are
   declared by hand; their slot numbers were checked against the SDK headers.
   The DLL is loaded at run time, so PouyaPlayer still starts on a PC that
   does not have it. */

typedef struct {
    GUID majortype, subtype;
    BOOL bFixedSizeSamples, bTemporalCompression;
    ULONG lSampleSize;
    GUID formattype;
    void *pUnk;
    ULONG cbFormat;
    BYTE *pbFormat;
} WmMediaType;

typedef HRESULT (WINAPI *PFN_Create)(void *, DWORD, void **);
typedef HRESULT (WINAPI *PFN_QI)(void *, const GUID *, void **);
typedef ULONG   (WINAPI *PFN_Release)(void *);
typedef HRESULT (WINAPI *PFN_Open)(void *, const WCHAR *);
typedef HRESULT (WINAPI *PFN_Close)(void *);
typedef HRESULT (WINAPI *PFN_SetRange)(void *, unsigned __int64, __int64);
typedef HRESULT (WINAPI *PFN_GetNextSample)(void *, WORD, void **, unsigned __int64 *,
                                            unsigned __int64 *, DWORD *, DWORD *, WORD *);
typedef HRESULT (WINAPI *PFN_SetStreamsSelected)(void *, WORD, WORD *, int *);
typedef HRESULT (WINAPI *PFN_GetOutputCount)(void *, DWORD *);
typedef HRESULT (WINAPI *PFN_GetOutputProps)(void *, DWORD, void **);
typedef HRESULT (WINAPI *PFN_SetOutputProps)(void *, DWORD, void *);
typedef HRESULT (WINAPI *PFN_GetOutputFormatCount)(void *, DWORD, DWORD *);
typedef HRESULT (WINAPI *PFN_GetOutputFormat)(void *, DWORD, DWORD, void **);
typedef HRESULT (WINAPI *PFN_GetStreamNumberForOutput)(void *, DWORD, WORD *);
typedef HRESULT (WINAPI *PFN_GetMediaType)(void *, WmMediaType *, DWORD *);
typedef HRESULT (WINAPI *PFN_GetAttributeByName)(void *, WORD *, const WCHAR *, int *,
                                                 BYTE *, WORD *);
typedef HRESULT (WINAPI *PFN_GetBufferAndLength)(void *, BYTE **, DWORD *);

/* vtable slots (0-2 are IUnknown: QueryInterface, AddRef, Release) */
#define WM_S_RELEASE          2
#define WM_S_OPEN             3     /* IWMSyncReader */
#define WM_S_CLOSE            4
#define WM_S_SETRANGE         5
#define WM_S_GETNEXTSAMPLE    7
#define WM_S_SETSTREAMSSEL    8
#define WM_S_GETOUTPUTCOUNT   14
#define WM_S_GETOUTPUTPROPS   15
#define WM_S_SETOUTPUTPROPS   16
#define WM_S_GETFORMATCOUNT   17
#define WM_S_GETFORMAT        18
#define WM_S_STREAMFOROUTPUT  20
#define WM_S_GETMEDIATYPE     4     /* IWMOutputMediaProps */
#define WM_S_GETATTRBYNAME    5     /* IWMHeaderInfo */
#define WM_S_BUFFERANDLENGTH  7     /* INSSBuffer */

#define WM_SLOT(o, n) ((*(void ***)(o))[n])

static const GUID WM_IID_HeaderInfo =
    {0x96406bda, 0x2b2b, 0x11d3, {0xb3, 0x6b, 0x00, 0xc0, 0x4f, 0x61, 0x08, 0xff}};
static const GUID WM_TYPE_Audio =
    {0x73647561, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
static const GUID WM_SUBTYPE_PCM =
    {0x00000001, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};

static HMODULE g_wmvcore;
static void *g_wmr;                  /* the IWMSyncReader */
static WORD g_wmStream;              /* stream number of the audio */
static BYTE *g_wmBuf;                /* the sample being played out */
static DWORD g_wmCap, g_wmLen, g_wmPos;
static char g_wmErr[200];            /* why WMA failed, for the message box */

static void WmRelease(void *o)
{
    if (o) ((PFN_Release)WM_SLOT(o, WM_S_RELEASE))(o);
}

static void WmFail(const char *what, HRESULT hr)
{
    sprintf(g_wmErr, "Windows Media: %s (code 0x%08lX)", what, (unsigned long)hr);
}

static void CloseWma(void)
{
    if (g_wmr) {
        ((PFN_Close)WM_SLOT(g_wmr, WM_S_CLOSE))(g_wmr);
        WmRelease(g_wmr);
        g_wmr = NULL;
    }
    if (g_wmBuf) {
        free(g_wmBuf);
        g_wmBuf = NULL;
    }
    g_wmCap = g_wmLen = g_wmPos = 0;
}

/* Reads the media type of an output-properties object into 'mt' (a buffer of
   'cap' bytes); returns the WAVEFORMATEX if it is 16-bit PCM with 1-2 channels. */
static WAVEFORMATEX *WmPcm16(void *props, WmMediaType *mt, DWORD cap)
{
    DWORD need = 0;
    WAVEFORMATEX *wf;
    if (((PFN_GetMediaType)WM_SLOT(props, WM_S_GETMEDIATYPE))(props, NULL, &need) < 0
        || need == 0 || need > cap)
        return NULL;
    if (((PFN_GetMediaType)WM_SLOT(props, WM_S_GETMEDIATYPE))(props, mt, &need) < 0)
        return NULL;
    if (memcmp(&mt->majortype, &WM_TYPE_Audio, sizeof(GUID)) != 0 ||
        memcmp(&mt->subtype, &WM_SUBTYPE_PCM, sizeof(GUID)) != 0 ||
        mt->cbFormat < 16 || mt->pbFormat == NULL)
        return NULL;
    wf = (WAVEFORMATEX *)mt->pbFormat;
    if (wf->wFormatTag != 1 || wf->wBitsPerSample != 16 ||
        wf->nChannels < 1 || wf->nChannels > 2 || wf->nSamplesPerSec < 1000)
        return NULL;
    return wf;
}

/* Finds the audio output and makes it deliver 16-bit PCM. */
static int WmChooseOutput(void *rdr, DWORD *pOut, WAVEFORMATEX *pwf)
{
    static BYTE tbuf[1024];
    DWORD nOut = 0, o, nFmt, f;
    void *props;
    WAVEFORMATEX *wf;
    WmMediaType *mt = (WmMediaType *)tbuf;

    if (((PFN_GetOutputCount)WM_SLOT(rdr, WM_S_GETOUTPUTCOUNT))(rdr, &nOut) < 0)
        return 0;
    for (o = 0; o < nOut; o++) {
        /* first: does the default output already deliver 16-bit PCM? */
        props = NULL;
        if (((PFN_GetOutputProps)WM_SLOT(rdr, WM_S_GETOUTPUTPROPS))(rdr, o, &props) >= 0 && props) {
            wf = WmPcm16(props, mt, sizeof(tbuf));
            if (wf) {
                *pwf = *wf;
                *pOut = o;
                WmRelease(props);
                return 1;
            }
            WmRelease(props);
        }
        /* otherwise look through the formats this output offers */
        nFmt = 0;
        if (((PFN_GetOutputFormatCount)WM_SLOT(rdr, WM_S_GETFORMATCOUNT))(rdr, o, &nFmt) < 0)
            continue;
        for (f = 0; f < nFmt; f++) {
            props = NULL;
            if (((PFN_GetOutputFormat)WM_SLOT(rdr, WM_S_GETFORMAT))(rdr, o, f, &props) < 0 || !props)
                continue;
            wf = WmPcm16(props, mt, sizeof(tbuf));
            if (wf && ((PFN_SetOutputProps)WM_SLOT(rdr, WM_S_SETOUTPUTPROPS))(rdr, o, props) >= 0) {
                *pwf = *wf;
                *pOut = o;
                WmRelease(props);
                return 1;
            }
            WmRelease(props);
        }
    }
    return 0;
}

static int OpenWma(const WCHAR *wpath)
{
    PFN_Create create;
    void *rdr = NULL, *hdr = NULL;
    WAVEFORMATEX wf;
    DWORD out = 0;
    WORD stream = 0, one = 0, cb = 8;
    int sel = 2, type = 0;                    /* 2 = WMT_ON */
    BYTE val[8];
    unsigned __int64 dur = 0;
    HRESULT hr;

    g_wmErr[0] = 0;
    if (!g_wmvcore) g_wmvcore = LoadLibrary("wmvcore.dll");
    if (!g_wmvcore) {
        strcpy(g_wmErr, "Windows Media runtime (wmvcore.dll) is not installed");
        return 0;
    }
    create = (PFN_Create)GetProcAddress(g_wmvcore, "WMCreateSyncReader");
    if (!create) {
        strcpy(g_wmErr, "Windows Media runtime is too old");
        return 0;
    }
    hr = create(NULL, 0, &rdr);
    if (hr < 0 || !rdr) {
        WmFail("could not start the reader", hr);
        return 0;
    }
    hr = ((PFN_Open)WM_SLOT(rdr, WM_S_OPEN))(rdr, wpath);
    if (hr < 0) {
        WmFail("could not open the file", hr);
        WmRelease(rdr);
        return 0;
    }
    if (!WmChooseOutput(rdr, &out, &wf)) {
        strcpy(g_wmErr, "Windows Media: no 16-bit PCM output for this file");
        ((PFN_Close)WM_SLOT(rdr, WM_S_CLOSE))(rdr);
        WmRelease(rdr);
        return 0;
    }
    /* decode only the audio stream (a .wmv may also hold video) */
    if (((PFN_GetStreamNumberForOutput)WM_SLOT(rdr, WM_S_STREAMFOROUTPUT))(rdr, out, &stream) < 0)
        stream = 1;
    one = stream;
    ((PFN_SetStreamsSelected)WM_SLOT(rdr, WM_S_SETSTREAMSSEL))(rdr, 1, &one, &sel);

    /* length, from the file header (100-nanosecond units) */
    if (((PFN_QI)WM_SLOT(rdr, 0))(rdr, &WM_IID_HeaderInfo, &hdr) >= 0 && hdr) {
        WORD sn = 0;
        memset(val, 0, sizeof(val));
        if (((PFN_GetAttributeByName)WM_SLOT(hdr, WM_S_GETATTRBYNAME))(
                hdr, &sn, L"Duration", &type, val, &cb) >= 0 && type == 4 /* QWORD */)
            memcpy(&dur, val, 8);
        WmRelease(hdr);
    }

    SetFmt16(wf.nChannels, wf.nSamplesPerSec);
    if (dur > 0)
        g_totalFrames = (DWORD)(dur * wf.nSamplesPerSec / 10000000);
    else
        g_totalFrames = wf.nSamplesPerSec * 600UL;     /* unknown: guess 10 minutes */
    if (g_totalFrames == 0) {
        ((PFN_Close)WM_SLOT(rdr, WM_S_CLOSE))(rdr);
        WmRelease(rdr);
        strcpy(g_wmErr, "Windows Media: the file has no audio");
        return 0;
    }
    g_wmr = rdr;
    g_wmStream = stream;
    g_wmLen = g_wmPos = 0;
    g_src = SRC_WMA;
    return 1;
}

/* decoder thread: up to 'frames' frames of PCM; fewer or 0 at the end */
static DWORD ReadWma(BYTE *out, DWORD frames)
{
    DWORD want = frames * g_fmt.nBlockAlign, have = 0, n, len = 0, flags = 0, outn = 0;
    void *buf;
    BYTE *p = NULL;
    unsigned __int64 t = 0, d = 0;
    WORD sn = 0;
    BYTE *nb;

    while (have < want) {
        if (g_wmPos >= g_wmLen) {                 /* need the next sample */
            buf = NULL;
            if (((PFN_GetNextSample)WM_SLOT(g_wmr, WM_S_GETNEXTSAMPLE))(
                    g_wmr, g_wmStream, &buf, &t, &d, &flags, &outn, &sn) < 0 || !buf)
                break;                            /* end of the file (or an error) */
            len = 0;
            ((PFN_GetBufferAndLength)WM_SLOT(buf, WM_S_BUFFERANDLENGTH))(buf, &p, &len);
            if (len > g_wmCap) {
                nb = (BYTE *)realloc(g_wmBuf, len);
                if (!nb) {
                    WmRelease(buf);
                    break;
                }
                g_wmBuf = nb;
                g_wmCap = len;
            }
            if (len > 0 && p) memcpy(g_wmBuf, p, len);
            g_wmLen = p ? len : 0;
            g_wmPos = 0;
            WmRelease(buf);
            if (g_wmLen == 0) continue;
        }
        n = g_wmLen - g_wmPos;
        if (n > want - have) n = want - have;
        memcpy(out + have, g_wmBuf + g_wmPos, n);
        g_wmPos += n;
        have += n;
    }
    return have / g_fmt.nBlockAlign;
}

static void SeekWma(DWORD frame)
{
    unsigned __int64 t = (unsigned __int64)frame * 10000000 / g_fmt.nSamplesPerSec;
    ((PFN_SetRange)WM_SLOT(g_wmr, WM_S_SETRANGE))(g_wmr, t, 0);   /* 0 = to the end */
    g_wmPos = g_wmLen = 0;
}

#ifdef USE_TRACKER
/* ---------- tracker modules: MOD, XM, S3M, IT (libxmp-lite) ---------- */

#define MOD_RATE   44100      /* use 22050 here on very slow PCs */
#define MOD_MAXORD 256

static xmp_context g_xmp;
static int g_ordMs[MOD_MAXORD];   /* start time of every pattern-order, in ms */
static int g_nOrd;
static char g_modType[64];

static void CloseModule(void)
{
    if (g_xmp) {
        xmp_end_player(g_xmp);
        xmp_release_module(g_xmp);
        xmp_free_context(g_xmp);
        g_xmp = NULL;
    }
}

static int OpenModule(const WCHAR *wpath)
{
    struct xmp_frame_info fi;
    struct xmp_module_info mi;
    int i, n;

    g_xmp = xmp_create_context();
    if (!g_xmp) return 0;
    if (!MapFile(wpath, &g_map)) {
        xmp_free_context(g_xmp);
        g_xmp = NULL;
        return 0;
    }
    if (xmp_load_module_from_memory(g_xmp, g_map.data, (long)g_map.size) < 0) {
        UnmapFile(&g_map);
        xmp_free_context(g_xmp);
        g_xmp = NULL;
        return 0;
    }
    UnmapFile(&g_map);              /* the song is copied while loading */
    if (xmp_start_player(g_xmp, MOD_RATE, 0) < 0) {
        xmp_release_module(g_xmp);
        xmp_free_context(g_xmp);
        g_xmp = NULL;
        return 0;
    }
    xmp_get_frame_info(g_xmp, &fi);
    xmp_get_module_info(g_xmp, &mi);
    if (fi.total_time <= 0) {
        CloseModule();
        return 0;
    }

    /* The player can only jump to the start of a pattern-order, so find out
       where each one starts. The seek bar snaps to these points. */
    n = mi.mod->len;
    if (n > MOD_MAXORD) n = MOD_MAXORD;
    if (n < 1) n = 1;
    for (i = 0; i < n; i++) {
        xmp_set_position(g_xmp, i);
        xmp_play_frame(g_xmp);
        xmp_get_frame_info(g_xmp, &fi);
        g_ordMs[i] = fi.time;
    }
    g_nOrd = n;
    xmp_restart_module(g_xmp);
    xmp_play_buffer(g_xmp, NULL, 0, 0);            /* reset the buffer state */
    xmp_get_frame_info(g_xmp, &fi);

    strncpy(g_modType, mi.mod->type, sizeof(g_modType) - 1);
    g_modType[sizeof(g_modType) - 1] = 0;
    SetFmt16(2, MOD_RATE);
    g_totalFrames = (DWORD)((unsigned __int64)fi.total_time * MOD_RATE / 1000);
    g_src = SRC_MOD;
    return g_totalFrames > 0;
}

/* nearest pattern start at or before 'frame' */
static DWORD ModSnap(DWORD frame, int *pOrder)
{
    DWORD ms = (DWORD)((unsigned __int64)frame * 1000 / MOD_RATE);
    int i, best = 0;
    for (i = 1; i < g_nOrd; i++)
        if ((DWORD)g_ordMs[i] <= ms && g_ordMs[i] > g_ordMs[best])
            best = i;
    if (pOrder) *pOrder = best;
    return (DWORD)((unsigned __int64)g_ordMs[best] * MOD_RATE / 1000);
}

static void SeekModule(DWORD frame)
{
    int order = 0;
    ModSnap(frame, &order);
    xmp_restart_module(g_xmp);
    xmp_set_position(g_xmp, order);
    xmp_play_buffer(g_xmp, NULL, 0, 0);
}

/* decoder thread: render 'frames' frames; returns 0 at the end of the song */
static DWORD ReadModule(BYTE *out, DWORD frames)
{
    if (xmp_play_buffer(g_xmp, out, (int)(frames * 4), 1) < 0)
        return 0;
    return frames;
}

#endif

/* tracker seeks can only land on the start of a pattern */
static DWORD SnapStart(DWORD frame)
{
#ifdef USE_TRACKER
    if (g_src == SRC_MOD) return ModSnap(frame, NULL);
#endif
    return frame;
}

/* decode up to 'frames' frames into out; returns frames actually produced.
   Called only from the decoder thread. */
static DWORD ReadAudio(BYTE *out, DWORD frames)
{
    switch (g_src) {
    case SRC_PCM:
        return ReadPcm(out, frames);
    case SRC_WMA:
        return ReadWma(out, frames);
#ifdef USE_TRACKER
    case SRC_MOD:
        return ReadModule(out, frames);
#endif
    case SRC_FLAC:
        return (DWORD)drflac_read_pcm_frames_s16(g_flac, frames, (drflac_int16 *)out);
    case SRC_MP3:
        return (DWORD)drmp3_read_pcm_frames_s16(&g_mp3, frames, (drmp3_int16 *)out);
#ifdef USE_VORBIS
    case SRC_OGG:
        return (DWORD)stb_vorbis_get_samples_short_interleaved(
                   g_ogg, g_fmt.nChannels, (short *)out,
                   (int)(frames * g_fmt.nChannels));
#endif
    }
    return 0;
}

/* Called only from the decoder thread. */
static void SeekAudio(DWORD frame)
{
    switch (g_src) {
    case SRC_PCM:
        SeekPcm(frame);
        break;
    case SRC_WMA:
        SeekWma(frame);
        break;
#ifdef USE_TRACKER
    case SRC_MOD:
        SeekModule(frame);
        break;
#endif
    case SRC_FLAC:
        drflac_seek_to_pcm_frame(g_flac, frame);
        break;
    case SRC_MP3:
        drmp3_seek_to_pcm_frame(&g_mp3, frame);
        break;
#ifdef USE_VORBIS
    case SRC_OGG:
        stb_vorbis_seek(g_ogg, frame);
        break;
#endif
    }
}

/* ---------- decoder thread ---------- */

static unsigned __stdcall DecodeThread(void *arg)
{
    DWORD myGen = 0, target, want, got;
    int doSeek, slot, post;

    (void)arg;
    CoInitialize(NULL);
    for (;;) {
        doSeek = 0;
        slot = -1;
        target = 0;

        EnterCriticalSection(&g_cs);
        if (g_quit) {
            LeaveCriticalSection(&g_cs);
            break;
        }
        if (g_active) {
            if (myGen != g_gen) {
                myGen = g_gen;
                target = g_reqFrame;
                g_decPos = target;
                doSeek = 1;
            }
            if (!g_eof && g_qCount < NCHUNK)
                slot = g_qWrite;
            if (doSeek || slot >= 0)
                g_busy = 1;
        }
        LeaveCriticalSection(&g_cs);

        if (!g_busy) {
            Sleep(10);
            continue;
        }

        if (doSeek) SeekAudio(target);

        got = 0;
        if (slot >= 0) {
            want = (g_decPos < g_totalFrames) ? g_totalFrames - g_decPos : 0;
            if (want > g_chunkFrames) want = g_chunkFrames;
            if (want) got = ReadAudio(g_chunks[slot].data, want);
        }

        post = 0;
        EnterCriticalSection(&g_cs);
        g_busy = 0;
        /* if a newer request arrived meanwhile, this chunk is stale: drop it */
        if (slot >= 0 && g_active && myGen == g_gen) {
            if (got > 0) {
                g_chunks[slot].frames = got;
                g_decPos += got;
                g_qWrite = (g_qWrite + 1) % NCHUNK;
                g_qCount++;
            } else {
                g_eof = 1;
            }
            post = 1;
        }
        LeaveCriticalSection(&g_cs);

        if (post) PostMessage(g_wnd, WM_APP_DATA, 0, 0);
    }
    CoUninitialize();
    return 0;
}

/* stop the decoder from touching the source (needed before open/close) */
static void PauseProducer(void)
{
    EnterCriticalSection(&g_cs);
    g_active = 0;
    LeaveCriticalSection(&g_cs);
    while (g_busy) Sleep(1);
}

/* ask the decoder to continue from 'frame' and drop everything queued */
static void RestartProducer(DWORD frame)
{
    EnterCriticalSection(&g_cs);
    g_gen++;
    g_reqFrame = frame;
    g_qRead = g_qWrite = g_qCount = 0;
    g_eof = 0;
    LeaveCriticalSection(&g_cs);
}

static void FreeChunks(void)
{
    int i;
    for (i = 0; i < NCHUNK; i++) {
        if (g_chunks[i].data) {
            free(g_chunks[i].data);
            g_chunks[i].data = NULL;
        }
        g_chunks[i].frames = 0;
    }
    if (g_pcmTmp) {
        free(g_pcmTmp);
        g_pcmTmp = NULL;
    }
}

static int AllocChunks(void)
{
    int i;
    DWORD bytes;

    g_chunkFrames = g_fmt.nSamplesPerSec * CHUNKMS / 1000;
    if (g_chunkFrames < 256) g_chunkFrames = 256;
    bytes = g_chunkFrames * g_fmt.nBlockAlign;
    for (i = 0; i < NCHUNK; i++) {
        g_chunks[i].data = (BYTE *)malloc(bytes);
        g_chunks[i].frames = 0;
        if (!g_chunks[i].data) {
            FreeChunks();
            return 0;
        }
    }
    if (g_src == SRC_PCM) {
        g_pcmTmp = (BYTE *)malloc(g_chunkFrames * g_srcBlock);
        if (!g_pcmTmp) {
            FreeChunks();
            return 0;
        }
    }
    g_qRead = g_qWrite = g_qCount = 0;
    return 1;
}

/* ---------- helpers ---------- */

static DWORD CurPos(void)
{
    MMTIME t;
    MCI_STATUS_PARMS sp;
    DWORD f;

    if (g_src == SRC_MCI) {
        if (g_mciDev && g_playing) {
            memset(&sp, 0, sizeof(sp));
            sp.dwItem = MCI_STATUS_POSITION;
            if (mciSendCommand(g_mciDev, MCI_STATUS, MCI_STATUS_ITEM,
                               (DWORD)&sp) == 0) {
                f = (DWORD)sp.dwReturn;
                if (f > g_totalFrames) f = g_totalFrames;
                return f;
            }
        }
        return g_pos;
    }
    if (g_wo && g_fmt.nBlockAlign) {
        t.wType = TIME_BYTES;
        if (waveOutGetPosition(g_wo, &t, sizeof(t)) == MMSYSERR_NOERROR
            && t.wType == TIME_BYTES) {
            f = g_base + t.u.cb / g_fmt.nBlockAlign;
            if (f > g_totalFrames) f = g_totalFrames;
            return f;
        }
    }
    return g_pos;
}

static void UpdateUI(void)
{
    char s[64];
    DWORD rate = UnitsPerSec();
    DWORD cur, tot;
    if (!g_loaded || rate == 0) return;
    cur = CurPos() / rate;
    tot = g_totalFrames / rate;
    sprintf(s, "%lu:%02lu / %lu:%02lu", cur / 60, cur % 60, tot / 60, tot % 60);
    SetWindowText(g_time, s);
    SetWindowText(g_status, !g_playing ? "Stopped" : g_paused ? "Paused" : "Playing");
    if (!g_dragging)
        SendMessage(g_seek, TBM_SETPOS, TRUE, (LPARAM)cur);
}

/* ---------- playback ---------- */

static void StopWave(void)
{
    int i;
    if (g_wo) {
        g_playing = 0;
        waveOutReset(g_wo);
        for (i = 0; i < NBUF; i++)
            if (g_whdr[i].dwFlags & WHDR_PREPARED)
                waveOutUnprepareHeader(g_wo, &g_whdr[i], sizeof(WAVEHDR));
        waveOutClose(g_wo);
        g_wo = 0;
    }
    for (i = 0; i < NBUF; i++) {
        if (g_wbufs[i]) { free(g_wbufs[i]); g_wbufs[i] = NULL; }
    }
    g_pending = 0;
}

static void StopPlayback(void)
{
    if (g_src == SRC_MCI) {
        if (g_mciDev && g_playing)
            mciSendCommand(g_mciDev, MCI_STOP, 0, 0);
    } else {
        StopWave();
    }
    g_playing = 0;
    g_paused = 0;
}

static void ApplyVolume(void)
{
    DWORD v = (DWORD)g_volume * 0xFFFF / 100;
    if (g_wo && g_volSet && !g_softVol)
        waveOutSetVolume(g_wo, v | (v << 16));
}

/* move decoded chunks into free waveOut buffers; detect end of the song */
static void FeedWave(void)
{
    int i, got, done;
    DWORD frames;

    if (!g_wo || !g_playing) return;

    for (i = 0; i < NBUF; i++) {
        if (!g_wfree[i]) continue;
        got = 0;
        frames = 0;
        EnterCriticalSection(&g_cs);
        if (g_qCount > 0) {
            frames = g_chunks[g_qRead].frames;
            memcpy(g_wbufs[i], g_chunks[g_qRead].data,
                   frames * g_fmt.nBlockAlign);
            g_qRead = (g_qRead + 1) % NCHUNK;
            g_qCount--;
            got = 1;
        }
        LeaveCriticalSection(&g_cs);
        if (!got) break;
        if (g_softVol && g_volume < 100) {
            short *p = (short *)g_wbufs[i];
            DWORD k, n = frames * g_fmt.nChannels;
            for (k = 0; k < n; k++) p[k] = (short)((long)p[k] * g_volume / 100);
        }

        g_whdr[i].dwBufferLength = frames * g_fmt.nBlockAlign;
        g_wfree[i] = 0;
        g_pending++;
        if (waveOutWrite(g_wo, &g_whdr[i], sizeof(WAVEHDR)) != MMSYSERR_NOERROR) {
            g_wfree[i] = 1;
            g_pending--;
        }
    }

    EnterCriticalSection(&g_cs);
    done = g_eof && g_qCount == 0;
    LeaveCriticalSection(&g_cs);

    if (done && g_pending == 0) {           /* the song has finished */
        StopPlayback();
        g_pos = 0;
        g_base = 0;
        SendMessage(g_seek, TBM_SETPOS, TRUE, 0);
        UpdateUI();
        PostMessage(g_wnd, WM_APP_NEXT, g_session, 0);
    }
}

static void MciPlayFrom(DWORD ms)
{
    MCI_PLAY_PARMS pp;
    memset(&pp, 0, sizeof(pp));
    pp.dwCallback = (DWORD)g_wnd;
    pp.dwFrom = ms;
    mciSendCommand(g_mciDev, MCI_PLAY, MCI_NOTIFY | MCI_FROM, (DWORD)&pp);
    g_playing = 1;
    g_paused = 0;
}

static int StartPlayback(DWORD start)
{
    int i;
    DWORD bytes;

    if (!g_loaded) return 0;
    StopPlayback();
    g_session++;

    if (start >= g_totalFrames) start = 0;
    start = SnapStart(start);
    g_pos = start;
    g_base = start;

    if (g_src == SRC_MCI) {
        MciPlayFrom(start);
        UpdateUI();
        return 1;
    }

    RestartProducer(start);

    if (waveOutOpen(&g_wo, WAVE_MAPPER, &g_fmt, (DWORD)g_wnd, 0,
                    CALLBACK_WINDOW) != MMSYSERR_NOERROR) {
        g_wo = 0;
        MessageBox(g_wnd, "Could not open the sound device.", "PouyaPlayer",
                   MB_OK | MB_ICONERROR);
        return 0;
    }

    {
        WAVEOUTCAPS caps;
        UINT id = 0;
        g_softVol = waveOutGetID(g_wo, &id) != MMSYSERR_NOERROR ||
                    waveOutGetDevCaps(id, &caps, sizeof(caps)) != MMSYSERR_NOERROR ||
                    !(caps.dwSupport & WAVECAPS_VOLUME);
        ApplyVolume();
    }

    bytes = g_chunkFrames * g_fmt.nBlockAlign;
    for (i = 0; i < NBUF; i++) {
        g_wbufs[i] = (char *)malloc(bytes);
        memset(&g_whdr[i], 0, sizeof(WAVEHDR));
        g_whdr[i].lpData = g_wbufs[i];
        g_whdr[i].dwBufferLength = bytes;
        g_whdr[i].dwUser = (DWORD)i;
        waveOutPrepareHeader(g_wo, &g_whdr[i], sizeof(WAVEHDR));
        g_wfree[i] = 1;
    }
    g_pending = 0;
    g_playing = 1;
    g_paused = 0;

    FeedWave();      /* usually nothing yet; the decoder posts WM_APP_DATA */
    UpdateUI();
    return 1;
}

static void OnBufferDone(WAVEHDR *h)
{
    int i;
    if (!g_wo || !g_playing) return;
    i = (int)h->dwUser;
    /* ignore leftover messages from a session that was just reset */
    if (i < 0 || i >= NBUF || g_wfree[i] || !(h->dwFlags & WHDR_DONE))
        return;
    g_wfree[i] = 1;
    g_pending--;
    FeedWave();
}

static void TogglePlay(void)
{
    if (!g_loaded) return;
    if (g_playing && !g_paused) {
        if (g_src == SRC_MCI && strcmp(g_mciHow, "sequencer") == 0) {
            g_pos = CurPos();       /* the MIDI driver has no resume */
            mciSendCommand(g_mciDev, MCI_STOP, 0, 0);
        } else if (g_src == SRC_MCI) mciSendCommand(g_mciDev, MCI_PAUSE, 0, 0);
        else waveOutPause(g_wo);
        g_paused = 1;
    } else if (g_playing && g_paused) {
        if (g_src == SRC_MCI && strcmp(g_mciHow, "sequencer") == 0) MciPlayFrom(g_pos);
        else if (g_src == SRC_MCI) mciSendCommand(g_mciDev, MCI_RESUME, 0, 0);
        else waveOutRestart(g_wo);
        g_paused = 0;
    } else {
        StartPlayback(g_pos);
    }
    UpdateUI();
}

static void DoStop(void)
{
    StopPlayback();
    g_pos = 0;
    g_base = 0;
    SendMessage(g_seek, TBM_SETPOS, TRUE, 0);
    UpdateUI();
}

/* ---------- loading ---------- */

enum { FMT_UNKNOWN, FMT_WAV, FMT_FLAC, FMT_MP3, FMT_OGG, FMT_MIDI, FMT_AAC,
       FMT_AIFF, FMT_AU, FMT_MOD, FMT_WMA };

/* Look at the first bytes of the file. The extension is only a fallback,
   because files are often renamed (an AAC/M4A file called .mp3, for example). */
static int DetectFormat(const WCHAR *wpath)
{
    HANDLE h;
    BYTE b[64];
    DWORD rd = 0;
    static const BYTE asf[8] = {0x30, 0x26, 0xB2, 0x75, 0x8E, 0x66, 0xCF, 0x11};

    h = OpenRead(wpath);
    if (h == INVALID_HANDLE_VALUE) return FMT_UNKNOWN;
    memset(b, 0, sizeof(b));
    ReadFile(h, b, sizeof(b), &rd, NULL);
    CloseHandle(h);
    if (rd < 4) return FMT_UNKNOWN;

    if (memcmp(b, "fLaC", 4) == 0) return FMT_FLAC;
    if (memcmp(b, "OggS", 4) == 0) return FMT_OGG;
    if (memcmp(b, "MThd", 4) == 0) return FMT_MIDI;
    if (memcmp(b, "ID3", 3) == 0)  return FMT_MP3;
    if (memcmp(b, ".snd", 4) == 0) return FMT_AU;
    if (memcmp(b, "IMPM", 4) == 0) return FMT_MOD;                       /* Impulse Tracker */
    if (rd >= 17 && memcmp(b, "Extended Module: ", 17) == 0) return FMT_MOD;   /* FastTracker 2 */
    if (rd >= 48 && memcmp(b + 44, "SCRM", 4) == 0) return FMT_MOD;     /* Scream Tracker 3 */
    if (rd >= 12 && memcmp(b, "FORM", 4) == 0 &&
        (memcmp(b + 8, "AIFF", 4) == 0 || memcmp(b + 8, "AIFC", 4) == 0))
        return FMT_AIFF;
    if (rd >= 8 && memcmp(b, asf, 8) == 0) return FMT_WMA;               /* ASF: WMA / WMV */
    if (rd >= 12 && memcmp(b, "RIFF", 4) == 0) {
        if (memcmp(b + 8, "WAVE", 4) == 0) return FMT_WAV;
        if (memcmp(b + 8, "RMID", 4) == 0) return FMT_MIDI;
    }
    if (rd >= 8 && memcmp(b + 4, "ftyp", 4) == 0) return FMT_AAC;   /* MP4 / M4A */
    if (b[0] == 0xFF && (b[1] & 0xE0) == 0xE0)
        return (b[1] & 0x06) ? FMT_MP3 : FMT_AAC;   /* layer bits 00 = ADTS AAC */
    return FMT_UNKNOWN;
}

static int LoadFile(const WCHAR *wpath)
{
    const WCHAR *name, *ext;
    const char *kind = "";
    const char *msg = "Could not open (unsupported or damaged)";
    WCHAR wlabel[MAX_PATH + 160];
    char tail[160];
    int ok = 0, fmt;
    DWORD tot;

    g_mciErr[0] = 0;
    g_wmErr[0] = 0;
    StopPlayback();
    PauseProducer();
    CloseSource();
    FreeChunks();
    memset(&g_fmt, 0, sizeof(g_fmt));
    g_pos = 0;
    g_base = 0;

    SetWindowText(g_name, "Opening...");
    UpdateWindow(g_wnd);

    fmt = DetectFormat(wpath);
    ext = WExt(wpath);
    if (fmt == FMT_UNKNOWN && ext) {          /* fall back to the extension */
        if (WExtEq(ext, ".flac"))      fmt = FMT_FLAC;
        else if (WExtEq(ext, ".mp3"))  fmt = FMT_MP3;
        else if (WExtEq(ext, ".wav"))  fmt = FMT_WAV;
        else if (WExtEq(ext, ".ogg"))  fmt = FMT_OGG;
        else if (WExtEq(ext, ".mid") || WExtEq(ext, ".midi") ||
                 WExtEq(ext, ".rmi"))  fmt = FMT_MIDI;
        else if (WExtEq(ext, ".aif") || WExtEq(ext, ".aiff") ||
                 WExtEq(ext, ".aifc")) fmt = FMT_AIFF;
        else if (WExtEq(ext, ".au") || WExtEq(ext, ".snd")) fmt = FMT_AU;
        else if (WExtEq(ext, ".wma") || WExtEq(ext, ".asf")) fmt = FMT_WMA;
        else if (WExtEq(ext, ".mod") || WExtEq(ext, ".xm") ||
                 WExtEq(ext, ".s3m") || WExtEq(ext, ".it")) fmt = FMT_MOD;
    }

    switch (fmt) {
    case FMT_FLAC: ok = OpenFlac(wpath); kind = "FLAC"; break;
    case FMT_MP3:  ok = OpenMp3(wpath);  kind = "MP3";
                   msg = "The MP3 decoder could not read this file"; break;
    case FMT_WAV:  ok = OpenWav(wpath);  kind = "WAV";
                   msg = "Only uncompressed PCM or float WAV files are supported"; break;
    case FMT_AIFF: ok = OpenAiff(wpath); kind = "AIFF";
                   msg = "Could not read this AIFF (compressed AIFC?)"; break;
    case FMT_AU:   ok = OpenAu(wpath);   kind = "AU"; break;
    case FMT_MIDI: ok = OpenMci(wpath, "sequencer"); kind = "MIDI"; break;
    case FMT_WMA:  kind = "WMA";
                   ok = OpenWma(wpath);                         /* the Windows Media engine */
                   if (!ok) ok = OpenMci(wpath, "MPEGVideo");   /* fallback: old MCI route */
                   msg = "Windows cannot play this WMA (see the message)"; break;
    case FMT_MOD:
#ifdef USE_TRACKER
        ok = OpenModule(wpath); kind = "MOD";
        msg = "Could not read this module file";
#else
        msg = "Tracker modules are not enabled in this build";
#endif
        break;
    case FMT_OGG:
#ifdef USE_VORBIS
        ok = OpenOgg(wpath); kind = "OGG";
#else
        msg = "OGG is not enabled in this build";
#endif
        break;
    case FMT_AAC:
        msg = "This is AAC/MP4 audio, not a real MP3 (not supported yet)";
        break;
    }

    if (ok && g_src != SRC_MCI && !AllocChunks()) {
        CloseSource();
        ok = 0;
    }

    if (!ok) {
        SetWindowText(g_name, msg);
        if (!g_quiet && (g_mciErr[0] || g_wmErr[0])) {
            char box[1400];
            sprintf(box, "PouyaPlayer could not open this file through Windows.\n\n%s\n%s\n"
                         "For WMA: Windows Media Player 9 or newer must be installed, "
                         "and it must be able to play this same file.", g_wmErr, g_mciErr);
            MessageBox(g_wnd, box, "PouyaPlayer", MB_OK | MB_ICONINFORMATION);
        }
        SetWindowText(g_time, "0:00 / 0:00");
        SetWindowText(g_btnPlay, "Play");
        return 0;
    }
    g_loaded = 1;
    if (g_src != SRC_MCI) g_active = 1;
    if (wpath != g_nowPath) {
        wcsncpy(g_nowPath, wpath, MAX_PATH - 1);
        g_nowPath[MAX_PATH - 1] = 0;
    }

    name = WBase(wpath);
    if (g_src == SRC_MCI)
        sprintf(tail, "  [%s via %s%s]", kind, g_mciHow,
                g_mciGuessLen ? ", length unknown" : "");
#ifdef USE_TRACKER
    else if (g_src == SRC_MOD)
        sprintf(tail, "  [%s]", g_modType);
#endif
    else
        sprintf(tail, "  [%s %lu Hz %s]", kind, (unsigned long)g_fmt.nSamplesPerSec,
                g_fmt.nChannels == 1 ? "mono" : "stereo");
    MakeLabel(wlabel, sizeof(wlabel) / sizeof(WCHAR), name, tail);
    SetText(g_name, wlabel);

    tot = g_totalFrames / UnitsPerSec();
    SendMessage(g_seek, TBM_SETRANGE, TRUE, MAKELONG(0, tot));
    SendMessage(g_seek, TBM_SETPOS, TRUE, 0);

    return StartPlayback(0);
}

/* ---------- playlist ---------- */

static void SelectItem(int i)
{
    SendMessage(g_list, LB_SETSEL, FALSE, -1);
    SendMessage(g_list, LB_SETSEL, TRUE, i);
    SendMessage(g_list, LB_SETCARETINDEX, i, FALSE);
}

static void AddPath(const WCHAR *path)
{
    const WCHAR *name = WBase(path);
    WCHAR *copy;
    char a[MAX_PATH];

    if (g_count >= MAXLIST) return;
    g_played[g_count] = 0;
    copy = (WCHAR *)malloc((wcslen(path) + 1) * sizeof(WCHAR));
    if (!copy) return;
    wcscpy(copy, path);
    g_items[g_count++] = copy;
    if (g_nt) {
        pSendMessageW(g_list, LB_ADDSTRING, 0, (LPARAM)name);
    } else {
        WideCharToMultiByte(CP_ACP, 0, name, -1, a, sizeof(a), NULL, NULL);
        SendMessage(g_list, LB_ADDSTRING, 0, (LPARAM)a);
    }
}

/* Windows 98/ME hands over '?' for letters outside its code page, and '?'
   can never be part of a real file name */
static void AddAnsi(const char *a, int *bad)
{
    WCHAR w[MAX_PATH];
    if (strchr(a, '?')) {
        (*bad)++;
        return;
    }
    AnsiToWide(a, w, MAX_PATH);
    AddPath(w);
}

static void BadNames(int bad)
{
    if (bad)
        MessageBox(g_wnd, "Some files were skipped. Windows 98 and Me can only open "
                          "names that use the PC's own language. Rename those files.",
                   "PouyaPlayer", MB_OK | MB_ICONINFORMATION);
}

static int TryItem(int i, int quiet)
{
    int ok;
    g_cur = i;
    g_played[i] = 1;
    SelectItem(i);
    g_quiet = quiet;
    ok = LoadFile(g_items[i]);
    g_quiet = 0;
    return ok;
}

static void Remember(void)
{
    if (g_cur < 0) return;
    if (g_nHist == MAXLIST)
        memmove(g_hist, g_hist + 1, --g_nHist * sizeof(g_hist[0]));
    g_hist[g_nHist++] = g_cur;
}

/* play item i. step 0: only that one, with error messages.
   step 1 or -1: silently skip files that will not open. */
static int PlayIndex(int i, int step)
{
    if (i >= 0 && i < g_count) Remember();
    while (i >= 0 && i < g_count) {
        if (TryItem(i, step != 0)) return 1;
        if (!step) break;
        i += step;
    }
    return 0;
}

static int IsOn(HWND box)
{
    return SendMessage(box, BM_GETCHECK, 0, 0) == BST_CHECKED;
}

static void PlayNext(void)
{
    int i, n, pick, tries;

    if (!IsOn(g_shuf)) {
        if (!PlayIndex(g_cur + 1, 1) && g_repMode) PlayIndex(0, 1);
        return;
    }
    for (tries = 0; tries < g_count; tries++) {
        for (i = 0, n = 0; i < g_count; i++)
            if (!g_played[i] && i != g_cur) n++;
        if (n == 0) {                         /* everything has been heard */
            if (!g_repMode) { memset(g_played, 0, sizeof(g_played)); return; }
            memset(g_played, 0, sizeof(g_played));
            n = (g_cur >= 0) ? g_count - 1 : g_count;
            if (n == 0) { TryItem(0, 1); return; }
        }
        pick = rand() % n;
        for (i = 0; i < g_count; i++)
            if (!g_played[i] && i != g_cur && pick-- == 0) break;
        if (i >= g_count) return;
        Remember();
        if (TryItem(i, 1)) return;
    }
}

static void PlayPrev(void)
{
    /* 3 seconds or more into a song, Prev starts it again */
    if (g_loaded && CurPos() >= 3 * UnitsPerSec()) {
        StartPlayback(0);
        return;
    }
    if (IsOn(g_shuf) && g_nHist > 0) TryItem(g_hist[--g_nHist], 1);
    else if (g_count) TryItem((!IsOn(g_shuf) && g_cur > 0) ? g_cur - 1 :
                              (g_cur < 0 ? 0 : g_cur), 1);
}

static void RemoveItems(int all)
{
    int i, before = 0;
    for (i = g_count - 1; i >= 0; i--) {
        if (!all && SendMessage(g_list, LB_GETSEL, i, 0) <= 0) continue;
        if (i <= g_cur) before++;
        free(g_items[i]);
        memmove(&g_played[i], &g_played[i + 1], g_count - i - 1);
        g_nHist = 0;
        memmove(&g_items[i], &g_items[i + 1], (g_count - i - 1) * sizeof(g_items[0]));
        g_count--;
        SendMessage(g_list, LB_DELETESTRING, i, 0);
    }
    g_cur -= before;      /* "Next" continues from the same place */
}

/* replace: 1 = Open (new list), 0 = Add */
static void OpenDialog(int replace)
{
    static WCHAR wbuf[DLGCHARS];
    static char abuf[DLGCHARS];
    WCHAR full[MAX_PATH], *p;
    char afull[MAX_PATH], *q;
    int first, bad = 0, ok;
    size_t d;
    DWORD flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY |
                  OFN_ALLOWMULTISELECT | OFN_EXPLORER;

    wbuf[0] = wbuf[1] = 0;
    abuf[0] = abuf[1] = 0;
    if (g_nt) {
        OPENFILENAMEW ofnw;
        memset(&ofnw, 0, sizeof(ofnw));
        ofnw.lStructSize = sizeof(ofnw);
        ofnw.hwndOwner = g_wnd;
        ofnw.lpstrFilter =
            L"Audio files\0*.flac;*.mp3;*.ogg;*.wav;*.aif;*.aiff;*.aifc;*.au;*.snd;"
            L"*.mid;*.midi;*.rmi;*.wma;*.mod;*.xm;*.s3m;*.it\0"
            L"All files (*.*)\0*.*\0";
        ofnw.lpstrFile = wbuf;
        ofnw.nMaxFile = DLGCHARS;
        ofnw.Flags = flags;
        ok = pGetOpenFileNameW(&ofnw);
    } else {
        OPENFILENAME ofn;
        memset(&ofn, 0, sizeof(ofn));
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = g_wnd;
        ofn.lpstrFilter =
            "Audio files\0*.flac;*.mp3;*.ogg;*.wav;*.aif;*.aiff;*.aifc;*.au;*.snd;"
            "*.mid;*.midi;*.rmi;*.wma;*.mod;*.xm;*.s3m;*.it\0"
            "All files (*.*)\0*.*\0";
        ofn.lpstrFile = abuf;
        ofn.nMaxFile = DLGCHARS;
        ofn.Flags = flags;
        ok = GetOpenFileName(&ofn);
    }
    if (!ok) {
        if (CommDlgExtendedError())
            MessageBox(g_wnd, "The dialog failed. Try choosing fewer files.",
                       "PouyaPlayer", MB_OK);
        return;
    }
    if (replace) RemoveItems(1);
    first = g_count;

    /* result: one full path, or the folder followed by each name */
    if (g_nt) {
        d = wcslen(wbuf);
        p = wbuf + d + 1;
        if (!*p) AddPath(wbuf);
        for (; *p; p += wcslen(p) + 1) {
            if (d + wcslen(p) + 2 > MAX_PATH) continue;
            wcscpy(full, wbuf);
            if (full[d - 1] != L'\\') wcscat(full, L"\\");
            wcscat(full, p);
            AddPath(full);
        }
    } else {
        d = strlen(abuf);
        q = abuf + d + 1;
        if (!*q) AddAnsi(abuf, &bad);
        for (; *q; q += strlen(q) + 1) {
            if (d + strlen(q) + 2 > MAX_PATH) continue;
            strcpy(afull, abuf);
            if (*CharPrev(abuf, abuf + d) != '\\') strcat(afull, "\\");
            strcat(afull, q);
            AddAnsi(afull, &bad);
        }
    }
    BadNames(bad);
    if (replace || !g_loaded) PlayIndex(first, 1);
}

/* dropped files go to the end of the list; the first of them starts playing */
static void DropFiles(HDROP drop)
{
    WCHAR w[MAX_PATH];
    char a[MAX_PATH];
    UINT i, n = DragQueryFile(drop, 0xFFFFFFFF, NULL, 0);
    int first = g_count, bad = 0;

    for (i = 0; i < n; i++) {
        if (g_nt) {
            if (pDragQueryFileW(drop, i, w, MAX_PATH)) AddPath(w);
        } else if (DragQueryFile(drop, i, a, MAX_PATH)) {
            AddAnsi(a, &bad);
        }
    }
    DragFinish(drop);
    BadNames(bad);
    PlayIndex(first, 1);
}

/* ---------- M3U playlists ---------- */

/* .m3u8 = UTF-8 (any language), .m3u = the PC's code page (old players) */
static int PickList(WCHAR *out, int save)
{
    DWORD flags = OFN_PATHMUSTEXIST | OFN_HIDEREADONLY |
                  (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    char a[MAX_PATH];
    out[0] = 0;
    a[0] = 0;
    if (g_nt) {
        OPENFILENAMEW o;
        memset(&o, 0, sizeof(o));
        o.lStructSize = sizeof(o);
        o.hwndOwner = g_wnd;
        o.lpstrFilter = L"Playlists (*.m3u;*.m3u8)\0*.m3u;*.m3u8\0";
        o.lpstrFile = out;
        o.nMaxFile = MAX_PATH;
        o.lpstrDefExt = L"m3u8";
        o.Flags = flags;
        return save ? pGetSaveFileNameW(&o) : pGetOpenFileNameW(&o);
    } else {
        OPENFILENAME o;
        memset(&o, 0, sizeof(o));
        o.lStructSize = sizeof(o);
        o.hwndOwner = g_wnd;
        o.lpstrFilter = "Playlists (*.m3u;*.m3u8)\0*.m3u;*.m3u8\0";
        o.lpstrFile = a;
        o.nMaxFile = MAX_PATH;
        o.lpstrDefExt = "m3u";
        o.Flags = flags;
        if (!(save ? GetSaveFileName(&o) : GetOpenFileName(&o))) return 0;
        AnsiToWide(a, out, MAX_PATH);
        return 1;
    }
}

static int IsUtf8Name(const WCHAR *path)
{
    const WCHAR *e = WExt(path);
    return e && WExtEq(e, ".m3u8");
}

static void SaveList(void)
{
    WCHAR path[MAX_PATH];
    char line[MAX_PATH * 3 + 4], a[MAX_PATH];
    HANDLE h;
    DWORD wr;
    int i, n, utf8, skipped = 0, failed = 0;

    if (!PickList(path, 1)) return;
    utf8 = IsUtf8Name(path);
    if (g_nt)
        h = pCreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                         FILE_ATTRIBUTE_NORMAL, NULL);
    else {
        WideToAnsi(path, a, sizeof(a));
        h = CreateFile(a, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                       FILE_ATTRIBUTE_NORMAL, NULL);
    }
    if (h == INVALID_HANDLE_VALUE) {
        MessageBox(g_wnd, "Could not save the playlist.", "PouyaPlayer", MB_OK);
        return;
    }
    if (utf8 && !WriteFile(h, "\xEF\xBB\xBF", 3, &wr, NULL)) failed = 1;
    for (i = 0; i < g_count; i++) {
        if (utf8)
            n = WideCharToMultiByte(CP_UTF8, 0, g_items[i], -1, line,
                                    MAX_PATH * 3, NULL, NULL);
        else
            n = WideToAnsi(g_items[i], line, MAX_PATH) ? (int)strlen(line) + 1 : 0;
        if (n <= 0) { skipped++; continue; }
        memcpy(line + n - 1, "\r\n", 2);
        if (!WriteFile(h, line, (DWORD)n + 1, &wr, NULL)) failed = 1;
    }
    CloseHandle(h);
    if (failed)
        MessageBox(g_wnd, "Could not write the whole playlist.", "PouyaPlayer", MB_OK);
    else if (skipped)
        MessageBox(g_wnd, "Some names were left out. Save as .m3u8 to keep all languages.",
                   "PouyaPlayer", MB_OK);
}

static void LoadList(void)
{
    WCHAR path[MAX_PATH], item[MAX_PATH], full[MAX_PATH * 2];
    FileMap m;
    const char *p, *end, *q;
    UINT cp = CP_ACP;
    int n;
    size_t keep;

    if (!PickList(path, 0)) return;
    if (!MapFile(path, &m)) {
        MessageBox(g_wnd, "Could not read the playlist.", "PouyaPlayer", MB_OK);
        return;
    }
    p = (const char *)m.data;
    end = p + m.size;
    if (IsUtf8Name(path)) cp = CP_UTF8;
    if (m.size >= 3 && memcmp(p, "\xEF\xBB\xBF", 3) == 0) { p += 3; cp = CP_UTF8; }
    RemoveItems(1);
    for (; p < end; p = q + 1) {
        for (q = p; q < end && *q != '\n'; q++) ;
        n = (int)(q - p);
        if (n > 0 && p[n - 1] == '\r') n--;
        if (n <= 0 || *p == '#') continue;
        n = MultiByteToWideChar(cp, 0, p, n, item, MAX_PATH - 1);
        if (n <= 0) continue;
        item[n] = 0;
        /* names without a drive are relative to the playlist's folder */
        keep = 0;
        if (item[1] != L':' && !(item[0] == L'\\' && item[1] == L'\\'))
            keep = (item[0] == L'\\') ? 2 : (size_t)(WBase(path) - path);
        wcsncpy(full, path, keep);
        wcscpy(full + keep, item);
        if (wcslen(full) < MAX_PATH) AddPath(full);
    }
    UnmapFile(&m);
    if (IsOn(g_shuf)) PlayNext();
    else PlayIndex(0, 1);
}

/* ---------- file types (registry) ---------- */

#define PROGID "PouyaPlayer.Audio"
static const char *g_exts[] = { ".flac", ".mp3", ".ogg", ".wav", ".aif", ".aiff",
    ".au", ".mid", ".midi", ".rmi", ".wma", ".mod", ".xm", ".s3m", ".it" };

static void RegSet(HKEY root, const char *key, const char *name, const char *val)
{
    HKEY k;
    if (RegCreateKeyEx(root, key, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &k, NULL)) return;
    RegSetValueEx(k, name, 0, REG_SZ, (const BYTE *)val, (DWORD)strlen(val) + 1);
    RegCloseKey(k);
}

static void DeleteIfEmpty(HKEY root, const char *key)
{
    HKEY k;
    DWORD subs = 1, vals = 1;
    if (RegOpenKeyEx(root, key, 0, KEY_READ, &k)) return;
    RegQueryInfoKey(k, NULL, NULL, NULL, &subs, NULL, NULL, &vals, NULL, NULL, NULL, NULL);
    RegCloseKey(k);
    if (!subs && !vals) RegDeleteKey(root, key);
}

static void OneType(HKEY root, const char *ext, int add)
{
    char key[100], with[130], old[200];
    HKEY k;
    DWORD n = sizeof(old), type;

    sprintf(key, "Software\\Classes\\%s", ext);
    sprintf(with, "%s\\OpenWithProgids", key);
    if (RegCreateKeyEx(root, key, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &k, NULL)) return;
    old[0] = 0;
    if (RegQueryValueEx(k, "", NULL, &type, (BYTE *)old, &n)) old[0] = 0;
    old[sizeof(old) - 1] = 0;
    if (add) {
        if (old[0] && strcmp(old, PROGID))        /* remember who had it */
            RegSetValueEx(k, "PouyaPlayer.Backup", 0, REG_SZ, (BYTE *)old,
                          (DWORD)strlen(old) + 1);
        RegSetValueEx(k, "", 0, REG_SZ, (const BYTE *)PROGID, sizeof(PROGID));
        RegCloseKey(k);
        RegSet(root, with, PROGID, "");
        return;
    }
    if (!strcmp(old, PROGID)) {
        n = sizeof(old);
        if (!RegQueryValueEx(k, "PouyaPlayer.Backup", NULL, &type, (BYTE *)old, &n))
            RegSetValueEx(k, "", 0, REG_SZ, (BYTE *)old, n);
        else
            RegDeleteValue(k, "");
    }
    RegDeleteValue(k, "PouyaPlayer.Backup");
    RegCloseKey(k);
    if (!RegOpenKeyEx(root, with, 0, KEY_SET_VALUE, &k)) {
        RegDeleteValue(k, PROGID);
        RegCloseKey(k);
        DeleteIfEmpty(root, with);
    }
    DeleteIfEmpty(root, key);
}

static void FileTypes(void)
{
    HKEY root = g_nt ? HKEY_CURRENT_USER : HKEY_LOCAL_MACHINE;
    char exe[MAX_PATH], cmd[MAX_PATH + 12];
    int i, answer;

    answer = MessageBox(g_wnd, "Yes: open audio files with PouyaPlayer.\n"
                        "No: undo that.\nCancel: change nothing.",
                        "File types", MB_YESNOCANCEL | MB_ICONQUESTION);
    if (answer == IDCANCEL) return;
    if (!GetModuleFileName(NULL, exe, sizeof(exe)) || strchr(exe, '?')) {
        MessageBox(g_wnd, "Move PouyaPlayer to a folder with a simple name.",
                   "PouyaPlayer", MB_OK);
        return;
    }
    if (answer == IDYES) {
        sprintf(cmd, "\"%s\" \"%%1\"", exe);
        RegSet(root, "Software\\Classes\\" PROGID, "", "PouyaPlayer audio file");
        RegSet(root, "Software\\Classes\\" PROGID "\\shell\\open\\command", "", cmd);
        RegSet(root, "Software\\Classes\\Applications\\pouyaplayer.exe\\shell\\open\\command",
               "", cmd);
        sprintf(cmd, "%s,0", exe);
        RegSet(root, "Software\\Classes\\" PROGID "\\DefaultIcon", "", cmd);
    }
    for (i = 0; i < sizeof(g_exts) / sizeof(g_exts[0]); i++)
        OneType(root, g_exts[i], answer == IDYES);
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, NULL, NULL);
    MessageBox(g_wnd, "Done.", "File types", MB_OK);
}

/* ---------- one window, keyboard ---------- */

/* a file handed over by a second copy of the player */
static void TakeFile(const WCHAR *path)
{
    static DWORD last;
    char a[MAX_PATH];
    int first = g_count, bad = 0;
    DWORD now = GetTickCount();

    if (g_nt) AddPath(path);
    else {
        WideToAnsi(path, a, sizeof(a));
        AddAnsi(a, &bad);
    }
    /* several files opened together: play the first, queue the rest */
    if (g_count > first && (!last || now - last > 1500))
        PostMessage(g_wnd, WM_APP_PLAY, first, 0);
    last = now;
}

static void Nudge(HWND bar, int delta)
{
    int pos = (int)SendMessage(bar, TBM_GETPOS, 0, 0) + delta;
    SendMessage(bar, TBM_SETPOS, TRUE, pos < 0 ? 0 : pos);   /* the bar clamps the top */
    SendMessage(g_wnd, WM_HSCROLL, TB_ENDTRACK, (LPARAM)bar);
}

/* returns 1 if the key was a shortcut */
static int HotKey(const MSG *m)
{
    int id = 0, again = (m->lParam & 0x40000000L) != 0;

    if (m->message != WM_KEYDOWN || (m->hwnd != g_wnd && !IsChild(g_wnd, m->hwnd)))
        return 0;
    if (GetKeyState(VK_CONTROL) < 0) return 0;
    switch (m->wParam) {
    case VK_LEFT:  Nudge(g_seek, -5); return 1;
    case VK_RIGHT: Nudge(g_seek, 5);  return 1;
    case VK_UP:    if (m->hwnd == g_list) return 0; Nudge(g_vol, 5);  return 1;
    case VK_DOWN:  if (m->hwnd == g_list) return 0; Nudge(g_vol, -5); return 1;
    case 'P':      id = ID_PLAY; break;
    case VK_SPACE: id = g_playing ? ID_PAUSE : ID_PLAY; break;
    case 'S':      id = ID_STOP; break;
    case 'N':      id = ID_NEXT; break;
    case 'B':      id = ID_PREV; break;
    case 'O':      id = ID_OPEN; break;
    case 'A':      id = ID_ADD; break;
    case 'R':      id = ID_REP; break;
    case VK_DELETE: id = ID_REMOVE; break;
    case VK_F1:    id = ID_HELP_K; break;
    case 'H':      if (!again) SendMessage(g_shuf, BM_CLICK, 0, 0); return 1;
    case VK_RETURN:
        if (!again)
            PlayIndex((int)SendMessage(g_list, LB_GETCARETINDEX, 0, 0), 0);
        return 1;
    default: return 0;
    }
    if (!again) SendMessage(g_wnd, WM_COMMAND, id, 0);
    return 1;
}

/* ---------- window ---------- */

static HWND MakeCtl(const char *cls, const char *text, DWORD style,
                    int x, int y, int w, int h, int id)
{
    HWND c;
    if (g_nt) {            /* a Unicode control, so file names show in any language */
        WCHAR wcls[40], wtext[80];
        AnsiToWide(cls, wcls, 40);
        AnsiToWide(text, wtext, 80);
        c = pCreateWindowExW(0, wcls, wtext, WS_CHILD | WS_VISIBLE | style,
                             x, y, w, h, g_wnd, (HMENU)id, GetModuleHandle(NULL), NULL);
    } else {
        c = CreateWindow(cls, text, WS_CHILD | WS_VISIBLE | style,
                         x, y, w, h, g_wnd, (HMENU)id, GetModuleHandle(NULL), NULL);
    }
    SendMessage(c, WM_SETFONT, (WPARAM)GetStockObject(DEFAULT_GUI_FONT), TRUE);
    return c;
}

static LRESULT CALLBACK WndProc(HWND w, UINT m, WPARAM wp, LPARAM lp)
{
    unsigned tid;

    switch (m) {
    case WM_CREATE:
        g_wnd = w;
        InitializeCriticalSection(&g_cs);
        g_thread = (HANDLE)_beginthreadex(NULL, 0, DecodeThread, NULL, 0, &tid);
        if (g_thread)
            SetThreadPriority(g_thread, THREAD_PRIORITY_ABOVE_NORMAL);

        g_black = CreateSolidBrush(RGB(0, 0, 0));
        {   /* the small icon in the title bar and the big one for Alt+Tab */
            HICON sm = (HICON)LoadImage(GetModuleHandle(NULL), MAKEINTRESOURCE(1),
                                        IMAGE_ICON, 16, 16, 0);
            HICON bg = (HICON)LoadImage(GetModuleHandle(NULL), MAKEINTRESOURCE(1),
                                        IMAGE_ICON, 32, 32, 0);
            if (sm) SendMessage(w, WM_SETICON, ICON_SMALL, (LPARAM)sm);
            if (bg) SendMessage(w, WM_SETICON, ICON_BIG, (LPARAM)bg);
        }
        {
            HMENU bar = CreateMenu(), m;
            m = CreatePopupMenu();
            AppendMenu(m, MF_STRING, ID_OPEN, "&Open...\tO");
            AppendMenu(m, MF_STRING, ID_ADD, "&Add files...\tA");
            AppendMenu(m, MF_SEPARATOR, 0, NULL);
            AppendMenu(m, MF_STRING, ID_LOAD, "&Load playlist...");
            AppendMenu(m, MF_STRING, ID_SAVE, "&Save playlist...");
            AppendMenu(m, MF_SEPARATOR, 0, NULL);
            AppendMenu(m, MF_STRING, ID_TYPES, "File &types...");
            AppendMenu(m, MF_SEPARATOR, 0, NULL);
            AppendMenu(m, MF_STRING, ID_EXIT, "E&xit");
            AppendMenu(bar, MF_POPUP, (UINT)m, "&File");
            m = CreatePopupMenu();
            AppendMenu(m, MF_STRING, ID_PLAY, "&Play\tP");
            AppendMenu(m, MF_STRING, ID_PAUSE, "Pa&use\tSpace");
            AppendMenu(m, MF_STRING, ID_STOP, "&Stop\tS");
            AppendMenu(m, MF_SEPARATOR, 0, NULL);
            AppendMenu(m, MF_STRING, ID_PREV, "Pre&vious\tB");
            AppendMenu(m, MF_STRING, ID_NEXT, "&Next\tN");
            AppendMenu(bar, MF_POPUP, (UINT)m, "&Play");
            m = CreatePopupMenu();
            AppendMenu(m, MF_STRING, ID_HELP_K, "&Keys\tF1");
            AppendMenu(m, MF_STRING, ID_ABOUT, "&About PouyaPlayer");
            AppendMenu(bar, MF_POPUP, (UINT)m, "&Help");
            SetMenu(w, bar);
        }
        /* the black display, then the controls on top of it */
        MakeCtl("STATIC", "", SS_BLACKRECT, 0, 0, 440, 70, 0);
        g_name = MakeCtl("STATIC", "Drop an audio or music file here",
                         SS_LEFT | SS_NOPREFIX | SS_ENDELLIPSIS, 8, 10, 424, 20, 0);
        g_time = MakeCtl("STATIC", "0:00 / 0:00", SS_LEFT, 8, 42, 200, 18, 0);
        g_seek = MakeCtl(TRACKBAR_CLASS, "", TBS_HORZ | TBS_NOTICKS,
                         2, 72, 436, 28, ID_SEEK);
        g_btnPlay = MakeCtl("BUTTON", "Play", BS_PUSHBUTTON, 6, 102, 52, 26, ID_PLAY);
        MakeCtl("BUTTON", "Pause", BS_PUSHBUTTON, 60, 102, 52, 26, ID_PAUSE);
        MakeCtl("BUTTON", "Stop", BS_PUSHBUTTON, 114, 102, 52, 26, ID_STOP);
        MakeCtl("BUTTON", "|<", BS_PUSHBUTTON, 174, 102, 32, 26, ID_PREV);
        MakeCtl("BUTTON", "<<", BS_PUSHBUTTON, 208, 102, 32, 26, ID_REW);
        MakeCtl("BUTTON", ">>", BS_PUSHBUTTON, 242, 102, 32, 26, ID_FF);
        MakeCtl("BUTTON", ">|", BS_PUSHBUTTON, 276, 102, 32, 26, ID_NEXT);
        MakeCtl("BUTTON", "Mute", BS_PUSHBUTTON, 316, 102, 46, 26, ID_MUTE);
        g_vol = MakeCtl(TRACKBAR_CLASS, "", TBS_HORZ | TBS_NOTICKS,
                        364, 102, 72, 26, ID_VOL);
        {
            DWORD v = 0;                    /* start where Windows is now */
            if (waveOutGetVolume((HWAVEOUT)0, &v) == MMSYSERR_NOERROR)
                g_volume = (int)((LOWORD(v) * 100UL + 0x7FFF) / 0xFFFF);
            SendMessage(g_vol, TBM_SETRANGE, TRUE, MAKELONG(0, 100));
            SendMessage(g_vol, TBM_SETPOS, TRUE, g_volume);
        }
        g_shuf = MakeCtl("BUTTON", "Shuffle", BS_AUTOCHECKBOX, 6, 132, 64, 24, ID_SHUF);
        g_rep = MakeCtl("BUTTON", "Repeat: Off", BS_PUSHBUTTON, 74, 132, 88, 24, ID_REP);
        MakeCtl("BUTTON", "Add...", BS_PUSHBUTTON, 224, 132, 60, 24, ID_ADD);
        MakeCtl("BUTTON", "Remove", BS_PUSHBUTTON, 288, 132, 70, 24, ID_REMOVE);
        MakeCtl("BUTTON", "Clear", BS_PUSHBUTTON, 362, 132, 72, 24, ID_CLEAR);
        g_list = MakeCtl("LISTBOX", "", WS_BORDER | WS_VSCROLL | LBS_NOTIFY |
                         LBS_EXTENDEDSEL | LBS_NOINTEGRALHEIGHT,
                         6, 162, 428, 130, ID_LIST);
        g_status = MakeCtl("STATIC", "Ready", SS_LEFT | SS_SUNKEN, 0, 298, 440, 20, 0);
        srand((unsigned)GetTickCount());
        DragAcceptFiles(w, TRUE);
        SetTimer(w, ID_TIMER, 250, NULL);
        return 0;

    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case ID_OPEN: OpenDialog(1); break;
        case ID_ADD:  OpenDialog(0); break;
        case ID_PLAY:
            if (!g_loaded) PlayIndex(g_cur < 0 ? 0 : g_cur, 1);
            else if (g_paused) TogglePlay();           /* resume */
            else StartPlayback(g_playing ? 0 : g_pos); /* again = replay */
            break;
        case ID_PAUSE: if (g_playing) TogglePlay(); break;
        case ID_REP:
            g_repMode = g_repMode ? 0 : 2;       /* on = repeat this song */
            SetWindowText(g_rep, g_repMode ? "Repeat: On" : "Repeat: Off");
            break;
        case ID_PREV: PlayPrev(); break;
        case ID_NEXT: PlayNext(); break;
        case ID_LOAD: LoadList(); break;
        case ID_TYPES: FileTypes(); break;
        case ID_HELP_K:
            MessageBox(w, "P  play (again: restart)\nSpace  play / pause\nS  stop\n"
                       "B / N  previous / next\nLeft / Right  seek 5 seconds\n"
                       "Up / Down  volume\nR  repeat\nH  shuffle\nO  open\nA  add\n"
                       "Enter  play selected\nDelete  remove", "Keys", MB_OK);
            break;
        case ID_SAVE: SaveList(); break;
        case ID_SHUF:
            memset(g_played, 0, sizeof(g_played));
            if (g_cur >= 0) g_played[g_cur] = 1;
            g_nHist = 0;
            break;
        case ID_REMOVE: RemoveItems(0); break;
        case ID_CLEAR:  RemoveItems(1); break;
        case ID_LIST:
            if (HIWORD(wp) == LBN_DBLCLK)
                PlayIndex((int)SendMessage(g_list, LB_GETCARETINDEX, 0, 0), 0);
            break;
        case ID_STOP: DoStop();     break;
        case ID_REW: Nudge(g_seek, -10); break;
        case ID_FF:  Nudge(g_seek, 10);  break;
        case ID_EXIT: PostMessage(w, WM_CLOSE, 0, 0); break;
        case ID_ABOUT:
            MessageBox(w, "PouyaPlayer\nA small player for Windows 98 and newer.",
                       "About", MB_OK);
            break;
        case ID_MUTE:
            {
                static int saved = 50;
                int v = (int)SendMessage(g_vol, TBM_GETPOS, 0, 0);
                if (v > 0) { saved = v; Nudge(g_vol, -v); }
                else Nudge(g_vol, saved);
            }
            break;
        }
        return 0;

    case WM_HSCROLL:
        if ((HWND)lp == g_vol) {
            g_volume = (int)SendMessage(g_vol, TBM_GETPOS, 0, 0);
            g_volSet = 1;
            ApplyVolume();
        }
        if ((HWND)lp == g_seek) {
            WORD code = LOWORD(wp);
            if (code == TB_THUMBTRACK) {
                g_dragging = 1;
            } else if (code == TB_ENDTRACK) {
                DWORD sec = (DWORD)SendMessage(g_seek, TBM_GETPOS, 0, 0);
                DWORD fr;
                int wasPlaying = g_playing && !g_paused;
                g_dragging = 0;
                if (g_loaded && g_totalFrames > 0) {
                    fr = sec * UnitsPerSec();
                    if (fr >= g_totalFrames) fr = g_totalFrames - 1;
                    fr = SnapStart(fr);
                    if (wasPlaying) {
                        StartPlayback(fr);
                    } else {
                        StopPlayback();
                        g_pos = fr;
                        g_base = fr;
                    }
                    UpdateUI();
                }
            }
        }
        return 0;

    case MM_WOM_DONE:
        OnBufferDone((WAVEHDR *)lp);
        return 0;

    case WM_APP_DATA:
        FeedWave();
        return 0;

    case MM_MCINOTIFY:
        /* only a normal end of the MIDI song counts, not stop/seek */
        if (g_src == SRC_MCI && g_playing && wp == MCI_NOTIFY_SUCCESSFUL &&
            (UINT)lp == g_mciDev) {
            PostMessage(w, WM_APP_NEXT, g_session, 0);
            g_playing = 0;
            g_paused = 0;
            g_pos = 0;
            g_base = 0;
            SendMessage(g_seek, TBM_SETPOS, TRUE, 0);
            UpdateUI();
        }
        return 0;

    case WM_TIMER:
        UpdateUI();
        return 0;

    case WM_COPYDATA:
        {
            COPYDATASTRUCT *c = (COPYDATASTRUCT *)lp;
            WCHAR path[MAX_PATH];
            if (c->dwData != COPY_FILE || c->cbData > sizeof(path)) return FALSE;
            memset(path, 0, sizeof(path));
            memcpy(path, c->lpData, c->cbData);
            path[MAX_PATH - 1] = 0;
            TakeFile(path);
        }
        return TRUE;

    case WM_CTLCOLORSTATIC:
        if ((HWND)lp == g_name || (HWND)lp == g_time) {
            SetTextColor((HDC)wp, RGB(230, 230, 230));
            SetBkColor((HDC)wp, RGB(0, 0, 0));
            return (LRESULT)g_black;
        }
        break;

    case WM_APP_PLAY:
        PlayIndex((int)wp, 0);
        return 0;

    case WM_APP_NEXT:
        if (wp == g_session && !g_playing) {
            if (g_repMode == 2 && g_loaded) {
                g_quiet = 1;
                LoadFile(g_nowPath);       /* open it afresh, like Next does */
                g_quiet = 0;
            }
            else PlayNext();
        }
        return 0;

    case WM_DROPFILES:
        DropFiles((HDROP)wp);
        return 0;

    case WM_DESTROY:
        KillTimer(w, ID_TIMER);
        DeleteObject(g_black);
        StopPlayback();
        PauseProducer();
        EnterCriticalSection(&g_cs);
        g_quit = 1;
        LeaveCriticalSection(&g_cs);
        if (g_thread) {
            WaitForSingleObject(g_thread, 3000);
            CloseHandle(g_thread);
            g_thread = NULL;
        }
        CloseSource();
        FreeChunks();
        RemoveItems(1);
        DeleteCriticalSection(&g_cs);
        PostQuitMessage(0);
        return 0;
    }
    return g_nt ? pDefWindowProcW(w, m, wp, lp) : DefWindowProc(w, m, wp, lp);
}

/* the icon from pouyaplayer.rc (resource 1), or the plain Windows one */
static HICON LoadAppIcon(HINSTANCE inst)
{
    HICON ic = LoadIcon(inst, MAKEINTRESOURCE(1));
    return ic ? ic : LoadIcon(NULL, IDI_APPLICATION);
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmd, int show)
{
    WNDCLASS wc;
    RECT r;
    MSG msg;
    WCHAR first[MAX_PATH];
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;

    InitUnicode();
    /* a file passed on the command line (double-click, "Open with...") */
    /* a file passed on the command line (e.g. "Open with...") */
        first[0] = 0;
        if (g_nt) {
            ParseCmdW(pGetCommandLineW(), first, MAX_PATH);
        } else if (cmd && cmd[0]) {
            char p[MAX_PATH];
            int n = 0;
            const char *c2 = cmd;
            if (*c2 == '"') c2++;
            while (*c2 && *c2 != '"' && n < MAX_PATH - 1) p[n++] = *c2++;
            p[n] = 0;
            if (n) AnsiToWide(p, first, MAX_PATH);
        }

    CreateMutex(NULL, FALSE, "PouyaPlayerOneInstance");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND other = NULL;
        int t;
        for (t = 0; t < 30 && !(other = FindWindow("PouyaPlayerWnd", NULL)); t++)
            Sleep(100);
        if (other) {
            if (IsIconic(other)) ShowWindow(other, SW_RESTORE);
            SetForegroundWindow(other);
            if (first[0]) {
                COPYDATASTRUCT c;
                c.dwData = COPY_FILE;
                c.cbData = (DWORD)((wcslen(first) + 1) * sizeof(WCHAR));
                c.lpData = first;
                SendMessage(other, WM_COPYDATA, 0, (LPARAM)&c);
            }
            return 0;
        }
    }

    CoInitialize(NULL);
    InitCommonControls();

    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc   = WndProc;
    wc.hInstance     = inst;
    wc.hIcon         = LoadAppIcon(inst);
    wc.hCursor       = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = "PouyaPlayerWnd";

    r.left = 0; r.top = 0; r.right = 440; r.bottom = 318;
    AdjustWindowRect(&r, style, TRUE);

    if (g_nt) {                    /* a Unicode window on the NT family */
        WNDCLASSW wcw;
        memset(&wcw, 0, sizeof(wcw));
        wcw.lpfnWndProc   = WndProc;
        wcw.hInstance     = inst;
        wcw.hIcon         = LoadAppIcon(inst);
        wcw.hCursor       = LoadCursor(NULL, IDC_ARROW);
        wcw.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        wcw.lpszClassName = L"PouyaPlayerWnd";
        pRegisterClassW(&wcw);
        pCreateWindowExW(0, L"PouyaPlayerWnd", L"PouyaPlayer", style,
                         CW_USEDEFAULT, CW_USEDEFAULT,
                         r.right - r.left, r.bottom - r.top,
                         NULL, NULL, inst, NULL);
    } else {
        RegisterClass(&wc);
        CreateWindow("PouyaPlayerWnd", "PouyaPlayer", style,
                     CW_USEDEFAULT, CW_USEDEFAULT,
                     r.right - r.left, r.bottom - r.top,
                     NULL, NULL, inst, NULL);
    }
    ShowWindow(g_wnd, show);
    UpdateWindow(g_wnd);

        if (first[0]) {
            int bad = 0;
            if (g_nt) AddPath(first);
            else {
                char a[MAX_PATH];
                WideToAnsi(first, a, sizeof(a));
                AddAnsi(a, &bad);
            }
            BadNames(bad);
            PlayIndex(0, 0);
        }
    while (GetMessage(&msg, NULL, 0, 0) > 0) {
        if (HotKey(&msg)) continue;
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    CoUninitialize();
    return (int)msg.wParam;
}