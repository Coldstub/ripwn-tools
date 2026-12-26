/**
 * tg_noforwards_patch.c  (built as ripwn.exe, the --tg subtool)
 *
 * RAM patcher for the client-side "Restrict saving content" (noforwards)
 * gates of Telegram Desktop 7.3.3/7.5.x x64 on Windows 10 19045.
 *
 * usage: ripwn --tg [--pid N] [--all] [--check | --restore] [--force]
 *        ripwn --tg --hash <Telegram.exe>
 *        ripwn --tg --list-builds
 *
 * Attaches to a running Telegram.exe, identifies the build from the SHA-256
 * of its on-disk image, checks the bytes at every patch site against the
 * known originals, then rewrites the gates in the process's memory. Nothing
 * is written to disk; restarting the client puts the original code back.
 *
 * inputs : a running Telegram.exe whose image is one of the builds in
 *          registry\JSON files. With --force the file hash is skipped and
 *          the build is keyed on the PE header stamps plus the site bytes.
 * outputs: console report. Exit code 0 ok, 1 usage, 2 system error,
 *          3 validation failure.
 *
 * Sites and builds: telegram_restrict_saving_re/README.md (and Appendix E
 * for the 7.5.x overlay-gate records).
 *
 * Brand: ripwned, Matrix Vector CLI (design specification v1.0).
 * Written by Crystub · Published by ripwned · https://ripwned.rip
 * Toolkit binary is ripwn.exe; `--tg` selects this (the Telegram) subtool.
 * Branding lives in the presentation layer (output section) only; the
 * patch engine below it is unchanged. Source file keeps its development
 * name (tg_noforwards_patch.c) for history continuity.
 *
 * Built with clang-cl 23.1.1 over the MSVC 14.51 headers and static CRT,
 * linked with lld-link (build.cmd), on Windows 10.0.19045 with the Windows
 * SDK 10.0.28000.0. Build as x64.
 */

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define PSAPI_VERSION 2
#include <windows.h>
#include <tlhelp32.h>
#include <psapi.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "patch_table.h"
#include "registry.h"

#define EXIT_OK         0
#define EXIT_USAGE      1
#define EXIT_SYSTEM     2
#define EXIT_VALIDATION 3

// ripwned brand identity (Matrix Vector CLI, design specification v1.0).
// TOOL_NAME is the toolkit binary; TOOL_SUBTOOL the mode flag that selects
// this subtool. The two-word INVOCATION is the canonical form the user types.
#define TOOL_NAME       L"ripwn"
#define TOOL_SUBTOOL    L"--tg"
#define TOOL_INVOCATION TOOL_NAME L" " TOOL_SUBTOOL
#define TOOL_VERSION    L"1.0.0"
#define TOOL_VERSION_TAG L"v" TOOL_VERSION
#define TOOL_DESC       L"RAM Patching Utility"
#define TOOL_AUTHOR     L"Crystub"
#define TOOL_BRAND      L"ripwned"
#define TOOL_URL        L"https://ripwned.rip"
#define TOOL_ATTRIBUTION L"Written by " TOOL_AUTHOR L" · Published by " TOOL_BRAND
#define TOOL_TAGLINE    L"ripwned_ / Reverse Engineering · Systems · Security"

#define PROCESS_NAME    L"Telegram.exe"
#define HASH_CHUNK      (1u << 20)
#define PARKED_RETRIES  200         // tries to catch the target with no thread inside a gate

// least privilege that still lets the module and memory queries through
#define ACCESS_READ     (PROCESS_QUERY_INFORMATION | PROCESS_VM_READ)
#define ACCESS_WRITE    (ACCESS_READ | PROCESS_VM_WRITE | PROCESS_VM_OPERATION)

typedef char assert_x64[(sizeof(void*) == 8) ? 1 : -1];

// ---- output: Matrix Vector CLI (ripwned brand, design spec v1.0) ----
//
// Color is semantic, not decorative: level tags, values, paths and the brand
// banner carry tokens; body text stays neutral. Colors are off per handle for
// non-TTY output, for --no-color and for NO_COLOR, and on a console that
// cannot enable VT processing (degrade to plain rather than emit escapes a
// legacy console would print as text). Normal results go to stdout; errors,
// warnings, diagnostics and progress go to stderr. Every colored line ends
// with a reset so nothing leaks into the shell.

#ifndef ENABLE_VIRTUAL_TERMINAL_PROCESSING
#define ENABLE_VIRTUAL_TERMINAL_PROCESSING 0x0004
#endif

typedef enum {
    TK_BRAND, TK_BRAND_MID, TK_BRAND_LOW, TK_BRAND_DEEP,
    TK_TEXT, TK_MUTED, TK_SUCCESS, TK_INFO, TK_WARNING, TK_ERROR,
    TK_VALUE, TK_PATH, TK_ACTION, TK_BORDER,
    TK_COUNT
} cli_token;

static const uint8_t g_rgb[TK_COUNT][3] = {
    {120, 230, 163},   // BRAND      #78E6A3
    {101, 213, 149},   // BRAND_MID  #65D595
    { 69, 184, 129},   // BRAND_LOW  #45B881
    { 45, 146, 101},   // BRAND_DEEP #2D9265
    {211, 221, 214},   // TEXT       #D3DDD6
    {130, 150, 138},   // MUTED      #82968A
    {120, 230, 163},   // SUCCESS    #78E6A3
    {131, 201, 212},   // INFO       #83C9D4
    {226, 196, 138},   // WARNING    #E2C48A
    {237, 145, 152},   // ERROR      #ED9198
    {200, 180, 236},   // VALUE      #C8B4EC
    {184, 214, 196},   // PATH       #B8D6C4
    { 67, 245, 138},   // ACTION     #43F58A
    { 42,  59,  50},   // BORDER     #2A3B32
};

typedef struct {
    bool tty[2];      // per handle (0 stdout, 1 stderr): a console
    bool color[2];    // per handle: the resolved colour decision
    bool vt_failed;   // a console refused ENABLE_VIRTUAL_TERMINAL_PROCESSING
    bool ascii;       // --ascii: decorative glyphs and art fall back to ASCII
} cli_state;

static cli_state g_cli;
static wchar_t   g_separator[65];
static bool      g_progress = false;

// decorative glyphs and their plain equivalents under --ascii
static wchar_t cli_rule(void)  { return g_cli.ascii ? L'-' : L'─'; }
static wchar_t cli_fill(void)  { return g_cli.ascii ? L'#' : L'█'; }
static wchar_t cli_track(void) { return g_cli.ascii ? L'.' : L'░'; }

typedef struct {
    cli_token      token;
    bool           bold;
    bool           underline;
    const wchar_t* text;
} cli_span;

// --color=<mode>. auto: colour on a console that accepts VT sequences; always:
// colour whatever the destination; never: no colour at all.
typedef enum { COLOR_AUTO, COLOR_ALWAYS, COLOR_NEVER } color_mode;

static color_mode g_color_mode = COLOR_AUTO;

static bool color_mode_parse(const wchar_t* value, color_mode* out)
{
    if (wcscmp(value, L"auto") == 0) {
        *out = COLOR_AUTO;
        return true;
    }
    if (wcscmp(value, L"always") == 0) {
        *out = COLOR_ALWAYS;
        return true;
    }
    if (wcscmp(value, L"never") == 0) {
        *out = COLOR_NEVER;
        return true;
    }
    return false;
}

static void print_err(const wchar_t* fmt, ...);     // defined below

static void cli_init(int argc, wchar_t** argv)
{
    wchar_t no_color[8];
    int i, which;

    // NO_COLOR present and non-empty disables color, whatever its value;
    // --no-color and --color=<mode> then override it in argv order
    g_color_mode = GetEnvironmentVariableW(L"NO_COLOR", no_color, _countof(no_color)) == 0
                   ? COLOR_AUTO : COLOR_NEVER;
    for (i = 1; i < argc; i++) {
        if (wcscmp(argv[i], L"--no-color") == 0) {
            g_color_mode = COLOR_NEVER;
        } else if (wcscmp(argv[i], L"--ascii") == 0) {
            g_cli.ascii = true;
        } else if (wcsncmp(argv[i], L"--color=", 8) == 0) {
            color_mode_parse(argv[i] + 8, &g_color_mode);   // a bad value is parse_args's to report
        }
    }
    for (which = 0; which < 2; which++) {
        HANDLE h = GetStdHandle(which == 0 ? STD_OUTPUT_HANDLE : STD_ERROR_HANDLE);
        DWORD mode = 0;
        g_cli.tty[which] = h && h != INVALID_HANDLE_VALUE && GetConsoleMode(h, &mode);
        g_cli.color[which] = false;
        if (g_color_mode == COLOR_ALWAYS) {
            g_cli.color[which] = true;      // forced: no console and no VT needed
        } else if (g_color_mode == COLOR_AUTO && g_cli.tty[which]) {
            g_cli.color[which] = SetConsoleMode(h, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING) != 0;
            if (!g_cli.color[which]) {
                g_cli.vt_failed = true;
            }
        }
    }
    if (g_cli.vt_failed) {
        // say why there is no colour: a degraded console is not a bug
        print_err(L"[INFO] this console does not accept VT sequences; colors disabled");
    }
    for (i = 0; i < 64; i++) {
        g_separator[i] = cli_rule();
    }
    g_separator[64] = L'\0';
}

static size_t cli_append(wchar_t* out, size_t cap, size_t pos, const wchar_t* s)
{
    while (*s && pos + 1 < cap) {
        out[pos++] = *s++;
    }
    return pos;
}

static size_t cli_append_char(wchar_t* out, size_t cap, size_t pos, wchar_t c)
{
    if (pos + 1 < cap) {
        out[pos++] = c;
    }
    return pos;
}

static size_t cli_span_copy(wchar_t* out, size_t cap, size_t pos, const wchar_t* in, int from, int to)
{
    int i;
    for (i = from; i < to; i++) {
        pos = cli_append_char(out, cap, pos, in[i]);
    }
    return pos;
}

static size_t cli_sgr(wchar_t* out, size_t cap, size_t pos, cli_token t, bool bold, bool underline)
{
    wchar_t seq[48];
    _snwprintf_s(seq, _countof(seq), _TRUNCATE, L"\x1b[38;2;%u;%u;%um",
                 (unsigned)g_rgb[t][0], (unsigned)g_rgb[t][1], (unsigned)g_rgb[t][2]);
    pos = cli_append(out, cap, pos, seq);
    if (bold) {
        pos = cli_append(out, cap, pos, L"\x1b[1m");
    }
    if (underline) {
        pos = cli_append(out, cap, pos, L"\x1b[4m");
    }
    return pos;
}

// the same sequence from an explicit colour: the banner gradient. Weight and
// colour travel in one SGR, so a consumer can match the whole run.
static size_t cli_sgr_rgb(wchar_t* out, size_t cap, size_t pos, const uint8_t rgb[3], bool bold)
{
    wchar_t seq[48];
    _snwprintf_s(seq, _countof(seq), _TRUNCATE, L"\x1b[%d;38;2;%u;%u;%um",
                 bold ? 1 : 0, (unsigned)rgb[0], (unsigned)rgb[1], (unsigned)rgb[2]);
    return cli_append(out, cap, pos, seq);
}

static size_t cli_reset(wchar_t* out, size_t cap, size_t pos)
{
    return cli_append(out, cap, pos, L"\x1b[0m");
}

// raw write, no line break: the console branch and the redirected branch
static void cli_write(int which, const wchar_t* buf, size_t n)
{
    HANDLE out = GetStdHandle(which == 0 ? STD_OUTPUT_HANDLE : STD_ERROR_HANDLE);
    DWORD written = 0;

    if (!out || out == INVALID_HANDLE_VALUE) {
        return;
    }
    if (g_cli.tty[which]) {
        WriteConsoleW(out, buf, (DWORD)n, &written, NULL);
    } else {
        char utf8[32768];
        int m = WideCharToMultiByte(CP_UTF8, 0, buf, (int)n, utf8, (int)sizeof(utf8), NULL, NULL);
        if (m > 0) {
            WriteFile(out, utf8, (DWORD)m, &written, NULL);
        }
    }
}

static void cli_eol(int which)
{
    cli_write(which, g_cli.tty[which] ? L"\r\n" : L"\n", g_cli.tty[which] ? 2 : 1);
}

static bool cli_ident_char(wchar_t c)
{
    return (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z')
        || (c >= L'0' && c <= L'9') || c == L'_';
}

static bool cli_hex_digit(wchar_t c)
{
    return (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f') || (c >= L'A' && c <= L'F');
}

static bool cli_dec_digit(wchar_t c)
{
    return c >= L'0' && c <= L'9';
}

// Semantic highlighting over an already formatted plain line: the level tag
// or section header at the start, the state word or label column of a report
// row, then URLs, paths and numeric values inside the body. Everything else
// stays in the neutral body token.
static size_t cli_highlight(const wchar_t* in, int n, wchar_t* out, size_t cap)
{
    size_t pos = 0;
    int i = 0, indent, j, k;
    wchar_t word[24];
    cli_token t;

    pos = cli_sgr(out, cap, pos, TK_TEXT, false, false);
    while (i < n && in[i] == L' ') {
        pos = cli_append_char(out, cap, pos, in[i++]);
    }
    indent = i;

    if (i < n && in[i] == L'[') {
        j = i;
        while (j < n && in[j] != L']') {
            j++;
        }
        if (j < n && j - i - 1 < (int)_countof(word)) {
            for (k = i + 1; k < j; k++) {
                word[k - i - 1] = in[k];
            }
            word[j - i - 1] = L'\0';
            t = TK_COUNT;
            if (wcscmp(word, L" TARGET ") == 0 || wcscmp(word, L" EXECUTION ") == 0) {
                t = TK_BRAND;
            } else if (wcscmp(word, L"INFO") == 0) {
                t = TK_INFO;
            } else if (wcscmp(word, L" OK ") == 0 || wcscmp(word, L"SUCCESS") == 0) {
                t = TK_SUCCESS;
            } else if (wcscmp(word, L"WARN") == 0) {
                t = TK_WARNING;
            } else if (wcscmp(word, L"FAIL") == 0 || wcscmp(word, L"ABORTED") == 0) {
                t = TK_ERROR;
            } else if (wcscmp(word, L"SKIP") == 0 || wcscmp(word, L"DBG ") == 0) {
                t = TK_MUTED;
            }
            if (t != TK_COUNT) {
                bool header = t == TK_BRAND;
                pos = cli_sgr(out, cap, pos, t, header, false);
                pos = cli_span_copy(out, cap, pos, in, i, j + 1);
                pos = cli_sgr(out, cap, pos, TK_TEXT, false, false);
                i = j + 1;
            }
        }
    } else if (indent >= 2 && i < n) {
        j = i;
        while (j < n && cli_ident_char(in[j]) && j - i < (int)_countof(word) - 1) {
            j++;
        }
        for (k = i; k < j; k++) {
            word[k - i] = in[k];
        }
        word[j - i] = L'\0';
        t = TK_COUNT;
        if (wcscmp(word, L"original") == 0) {
            t = TK_MUTED;
        } else if (wcscmp(word, L"patched") == 0) {
            t = TK_SUCCESS;
        } else if (wcscmp(word, L"UNEXPECTED") == 0 || wcscmp(word, L"UNREADABLE") == 0) {
            t = TK_ERROR;
        } else if (j > i && j + 1 < n && in[j] == L' ' && in[j + 1] == L' ') {
            t = TK_MUTED;                       // the label column of a report row
        }
        if (t != TK_COUNT) {
            pos = cli_sgr(out, cap, pos, t, false, false);
            pos = cli_span_copy(out, cap, pos, in, i, j);
            pos = cli_sgr(out, cap, pos, TK_TEXT, false, false);
            i = j;
        }
    }

    while (i < n) {
        bool at_word_start = i == 0 || !cli_ident_char(in[i - 1]);
        const wchar_t* rest = in + i;

        if (at_word_start
            && (wcsncmp(rest, L"https://", 8) == 0 || wcsncmp(rest, L"http://", 7) == 0)) {
            j = i;
            while (j < n && in[j] != L' ') {
                j++;
            }
            pos = cli_sgr(out, cap, pos, TK_INFO, false, true);
            pos = cli_span_copy(out, cap, pos, in, i, j);
            pos = cli_sgr(out, cap, pos, TK_TEXT, false, false);
            i = j;
            continue;
        }
        if (at_word_start || in[i - 1] == L'(' || in[i - 1] == L'=') {
            j = i;
            while (j < n && in[j] != L' ') {
                j++;
            }
            for (k = i; k < j; k++) {
                if (in[k] == L'\\' || (in[k] == L':' && k + 1 < j && in[k + 1] == L'/')) {
                    break;
                }
            }
            if (k < j) {                        // a path: gray-green, whole token
                while (j > i && wcschr(L".,;:)", in[j - 1])) {
                    j--;
                }
                pos = cli_sgr(out, cap, pos, TK_PATH, false, false);
                pos = cli_span_copy(out, cap, pos, in, i, j);
                pos = cli_sgr(out, cap, pos, TK_TEXT, false, false);
                i = j;
                continue;
            }
        }
        if (at_word_start) {
            bool match = false;
            j = i;
            k = i;
            if (in[k] == L'v' || in[k] == L'V') {
                k++;
            }
            j = k;
            while (k < n && cli_dec_digit(in[k])) {
                k++;
            }
            if (k > j && k < n && in[k] == L'.') {          // version: 1.0.0, v1.0.0
                int parts = 0;
                while (k < n && in[k] == L'.') {
                    k++;
                    j = k;
                    while (k < n && cli_dec_digit(in[k])) {
                        k++;
                    }
                    if (k == j) {
                        k = j - 1;
                        break;
                    }
                    parts++;
                }
                if (parts >= 1 && (k >= n || !cli_ident_char(in[k]))) {
                    j = k;
                    match = true;
                }
            }
            if (!match) {
                k = i;
                if (k + 1 < n && in[k] == L'0' && (in[k + 1] == L'x' || in[k + 1] == L'X')) {
                    k += 2;
                    j = k;
                    while (k < n && cli_hex_digit(in[k])) {
                        k++;
                    }
                    if (k > j && (k >= n || !cli_ident_char(in[k]))) {
                        j = k;
                        match = true;
                    }
                } else {
                    j = k;
                    while (k < n && cli_hex_digit(in[k])) {
                        k++;
                    }
                    if (k - j >= 4 && (k >= n || !cli_ident_char(in[k]))) {
                        j = k;                  // offsets, stamps, digests
                        match = true;
                    } else {
                        k = i;
                        j = k;
                        while (k < n && cli_dec_digit(in[k])) {
                            k++;
                        }
                        if (k > j && (k >= n || (!cli_ident_char(in[k]) && in[k] != L'.'))) {
                            j = k;              // counts, pids, milliseconds
                            match = true;
                        }
                    }
                }
            }
            if (match) {
                pos = cli_sgr(out, cap, pos, TK_VALUE, false, false);
                pos = cli_span_copy(out, cap, pos, in, i, j);
                pos = cli_sgr(out, cap, pos, TK_TEXT, false, false);
                i = j;
                continue;
            }
        }
        pos = cli_append_char(out, cap, pos, in[i]);
        i++;
    }
    pos = cli_reset(out, cap, pos);
    out[pos] = L'\0';
    return pos;
}

static void cli_emit(int which, const wchar_t* buf, int n, bool highlight)
{
    if (g_cli.color[which] && highlight) {
        wchar_t hl[8192];
        size_t m = cli_highlight(buf, n, hl, _countof(hl));
        cli_write(which, hl, m);
    } else {
        cli_write(which, buf, (size_t)n);
    }
    cli_eol(which);
}

static void print_line(const wchar_t* fmt, ...)
{
    wchar_t buf[2048];
    va_list ap;
    int n;

    va_start(ap, fmt);
    n = _vsnwprintf(buf, (size_t)_countof(buf), fmt, ap);
    va_end(ap);
    if (n < 0) {
        buf[_countof(buf) - 1] = L'\0';
        n = (int)wcslen(buf);
    }
    cli_emit(0, buf, n, true);
}

// errors, warnings, diagnostics and progress: stderr, same highlighting
static void print_err(const wchar_t* fmt, ...)
{
    wchar_t buf[2048];
    va_list ap;
    int n;

    va_start(ap, fmt);
    n = _vsnwprintf(buf, (size_t)_countof(buf), fmt, ap);
    va_end(ap);
    if (n < 0) {
        buf[_countof(buf) - 1] = L'\0';
        n = (int)wcslen(buf);
    }
    cli_emit(1, buf, n, true);
}

// a line built from colored spans: banner, footer, help, version
static void emit_spans(int which, const cli_span* spans, size_t count)
{
    wchar_t buf[4096];
    size_t pos = 0, i;

    for (i = 0; i < count; i++) {
        if (g_cli.color[which]) {
            pos = cli_sgr(buf, _countof(buf), pos, spans[i].token, spans[i].bold, spans[i].underline);
        }
        pos = cli_append(buf, _countof(buf), pos, spans[i].text);
        if (g_cli.color[which]) {
            pos = cli_sgr(buf, _countof(buf), pos, TK_TEXT, false, false);
        }
    }
    if (g_cli.color[which]) {
        pos = cli_reset(buf, _countof(buf), pos);
    }
    buf[pos] = L'\0';
    cli_write(which, buf, pos);
    cli_eol(which);
}

static void emit_one(int which, cli_token token, bool bold, const wchar_t* text)
{
    cli_span span = { token, bold, false, text };
    emit_spans(which, &span, 1);
}

// ---- brand banner, watermark and attribution ----

// Banner art: the figlet renderings of RIPWNED for the three selectable
// fonts. Rows are padded to the font's width, so the per-column gradient and
// the NFO rule under the art share one width. slant and doom are pure ASCII;
// elite is built from block glyphs. Generated with the reference
// gen_banner.py, including the OKLab-interpolated BRAND (#78E6A3) -> VALUE
// (#C8B4EC) column colours, whose midpoint would otherwise go grey.
#define SLANT_COLS 46
#define ELITE_COLS 38
#define DOOM_COLS  45
#define ART_MAX_COLS 46

static const wchar_t* const g_art_slant[] = {
    L"    ____  ________ _       ___   ____________ ",
    L"   / __ \\/  _/ __ \\ |     / / | / / ____/ __ \\",
    L"  / /_/ // // /_/ / | /| / /  |/ / __/ / / / /",
    L" / _, _// // ____/| |/ |/ / /|  / /___/ /_/ / ",
    L"/_/ |_/___/_/     |__/|__/_/ |_/_____/_____/  ",
};

static const uint8_t g_rgb_slant[][3] = {
    {120, 230, 163}, {123, 229, 165}, {125, 228, 167}, {128, 227, 169}, {130, 226, 170},
    {132, 225, 172}, {135, 224, 174}, {137, 223, 176}, {139, 222, 178}, {141, 221, 179},
    {143, 220, 181}, {145, 219, 183}, {147, 218, 185}, {149, 217, 186}, {151, 216, 188},
    {153, 215, 190}, {155, 214, 191}, {157, 213, 193}, {159, 212, 195}, {161, 211, 196},
    {162, 210, 198}, {164, 209, 199}, {166, 207, 201}, {168, 206, 203}, {169, 205, 204},
    {171, 204, 206}, {173, 203, 207}, {174, 202, 209}, {176, 201, 211}, {177, 200, 212},
    {179, 198, 214}, {180, 197, 215}, {182, 196, 217}, {183, 195, 218}, {185, 194, 220},
    {186, 193, 221}, {188, 191, 223}, {189, 190, 224}, {191, 189, 226}, {192, 188, 227},
    {193, 186, 229}, {195, 185, 230}, {196, 184, 232}, {197, 183, 233}, {199, 181, 235},
    {200, 180, 236},
};

static const wchar_t* const g_art_elite[] = {
    L"▄▄▄  ▪   ▄▄▄·▄▄▌ ▐ ▄▌ ▐ ▄ ▄▄▄ .·▄▄▄▄  ",
    L"▀▄ █·██ ▐█ ▄███· █▌▐█•█▌▐█▀▄.▀·██▪ ██ ",
    L"▐▀▀▄ ▐█· ██▀·██▪▐█▐▐▌▐█▐▐▌▐▀▀▪▄▐█· ▐█▌",
    L"▐█•█▌▐█▌▐█▪·•▐█▌██▐█▌██▐█▌▐█▄▄▌██. ██ ",
    L".▀  ▀▀▀▀.▀    ▀▀▀▀ ▀▪▀▀ █▪ ▀▀▀ ▀▀▀▀▀• ",
};

static const uint8_t g_rgb_elite[][3] = {
    {120, 230, 163}, {123, 229, 165}, {126, 228, 168}, {129, 226, 170}, {132, 225, 172},
    {135, 224, 174}, {138, 223, 176}, {140, 222, 178}, {143, 220, 181}, {145, 219, 183},
    {148, 218, 185}, {150, 217, 187}, {153, 215, 189}, {155, 214, 191}, {157, 213, 193},
    {159, 212, 195}, {161, 210, 197}, {164, 209, 199}, {166, 208, 201}, {168, 206, 203},
    {170, 205, 205}, {172, 204, 207}, {174, 202, 209}, {176, 201, 210}, {178, 199, 212},
    {179, 198, 214}, {181, 197, 216}, {183, 195, 218}, {185, 194, 220}, {187, 192, 222},
    {188, 191, 223}, {190, 189, 225}, {192, 188, 227}, {193, 186, 229}, {195, 185, 231},
    {197, 183, 232}, {198, 182, 234}, {200, 180, 236},
};

static const wchar_t* const g_art_doom[] = {
    L"______ ___________ _    _ _   _  ___________ ",
    L"| ___ \\_   _| ___ \\ |  | | \\ | ||  ___|  _  \\",
    L"| |_/ / | | | |_/ / |  | |  \\| || |__ | | | |",
    L"|    /  | | |  __/| |/\\| | . ` ||  __|| | | |",
    L"| |\\ \\ _| |_| |   \\  /\\  / |\\  || |___| |/ / ",
    L"\\_| \\_|\\___/\\_|    \\/  \\/\\_| \\_/\\____/|___/  ",
};

static const uint8_t g_rgb_doom[][3] = {
    {120, 230, 163}, {123, 229, 165}, {125, 228, 167}, {128, 227, 169}, {130, 226, 171},
    {133, 225, 172}, {135, 224, 174}, {137, 223, 176}, {139, 222, 178}, {142, 221, 180},
    {144, 220, 181}, {146, 219, 183}, {148, 218, 185}, {150, 217, 187}, {152, 216, 188},
    {154, 215, 190}, {156, 213, 192}, {158, 212, 194}, {160, 211, 195}, {161, 210, 197},
    {163, 209, 199}, {165, 208, 200}, {167, 207, 202}, {168, 206, 203}, {170, 205, 205},
    {172, 203, 207}, {173, 202, 208}, {175, 201, 210}, {177, 200, 212}, {178, 199, 213},
    {180, 198, 215}, {181, 196, 216}, {183, 195, 218}, {184, 194, 219}, {186, 193, 221},
    {187, 192, 222}, {189, 190, 224}, {190, 189, 225}, {192, 188, 227}, {193, 187, 229},
    {195, 185, 230}, {196, 184, 232}, {197, 183, 233}, {199, 181, 235}, {200, 180, 236},
};

typedef struct {
    const wchar_t*         name;        // the --font value
    const wchar_t* const*  rows;
    size_t                 row_count;
    size_t                 width;
    const uint8_t        (*rgb)[3];     // one colour per column
    int                    ascii_index; // the font drawn under --ascii
} banner_font;

static const banner_font g_fonts[] = {
    { L"slant", g_art_slant, 5, SLANT_COLS, g_rgb_slant, 0 },   // slant -> slant
    { L"elite", g_art_elite, 5, ELITE_COLS, g_rgb_elite, 2 },   // elite -> doom
    { L"doom",  g_art_doom,  6, DOOM_COLS,  g_rgb_doom,  2 },   // doom  -> doom
};
#define FONT_COUNT (sizeof(g_fonts) / sizeof(g_fonts[0]))

_Static_assert(SLANT_COLS <= ART_MAX_COLS && ELITE_COLS <= ART_MAX_COLS
               && DOOM_COLS <= ART_MAX_COLS, "a banner font is wider than the art buffer");

static const banner_font* g_font = &g_fonts[2];    // doom, the default

// --font <name>; false when the name is not one of the three
static bool banner_font_select(const wchar_t* name)
{
    size_t i;

    for (i = 0; i < FONT_COUNT; i++) {
        if (wcscmp(g_fonts[i].name, name) == 0) {
            g_font = &g_fonts[i];
            return true;
        }
    }
    return false;
}

// The font actually drawn. --ascii swaps in the font's ASCII art: slant and
// doom are pure ASCII already; elite is built from half-blocks whose vertical
// joining no one-to-one mapping can recover, so it falls back to doom rather
// than print a pile of glyphs that no longer read as the word.
static const banner_font* banner_font_effective(void)
{
    return g_cli.ascii ? &g_fonts[g_font->ascii_index] : g_font;
}

static void emit_art(int which)
{
    const banner_font* font = banner_font_effective();
    wchar_t buf[ART_MAX_COLS * 32 + 64];
    size_t pos, row, col, len;

    for (row = 0; row < font->row_count; row++) {
        const wchar_t* line = font->rows[row];
        len = wcslen(line);
        while (len > 0 && line[len - 1] == L' ') {
            len--;                          // padding carries no colour
        }
        pos = 0;
        for (col = 0; col < len; col++) {
            if (g_cli.color[which] && line[col] != L' ') {
                pos = cli_sgr_rgb(buf, _countof(buf), pos, font->rgb[col], true);
            }
            pos = cli_append_char(buf, _countof(buf), pos, line[col]);
        }
        if (g_cli.color[which]) {
            pos = cli_reset(buf, _countof(buf), pos);
        }
        buf[pos] = L'\0';
        cli_write(which, buf, pos);
        cli_eol(which);
    }
}

static void emit_identity(int which)
{
    cli_span spans[3] = {
        { TK_BRAND, true,  false, TOOL_NAME },
        { TK_TEXT,  false, false, L" " },
        { TK_VALUE, false, false, TOOL_VERSION_TAG },
    };
    emit_spans(which, spans, 3);
}

// attribution and watermark, middle dot swapped out under --ascii
static void emit_attribution(int which)
{
    emit_one(which, TK_MUTED, false,
             g_cli.ascii ? L"Written by " TOOL_AUTHOR L" - Published by " TOOL_BRAND
                         : TOOL_ATTRIBUTION);
}

static void emit_tagline(int which)
{
    emit_one(which, TK_MUTED, false,
             g_cli.ascii ? L"ripwned_ / Reverse Engineering - Systems - Security"
                         : TOOL_TAGLINE);
}

// scene-style info block under the art: a rule carrying the tool name and
// version, then dot-aligned fields. The rule is U+2500 unless --ascii.
static void emit_nfo(int which)
{
    static const wchar_t* const keys[4] = { L"type", L"code", L"release", L"www" };
    const wchar_t* const values[4] = { TOOL_DESC, TOOL_AUTHOR, TOOL_BRAND, TOOL_URL };
    static const cli_token tokens[4] = { TK_TEXT, TK_MUTED, TK_MUTED, TK_INFO };
    static const bool bold[4] = { true, false, false, false };
    wchar_t head[4], tail[ART_MAX_COLS + 1], field[32];
    cli_span spans[7];
    size_t pos, i, tail_len;
    int k;

    emit_one(which, TK_TEXT, false, L"");

    // Rule reads: ───[ ripwn --tg v1.0.0 ]────────  — TOOL_NAME and TOOL_SUBTOOL
    // carry different token colours so --tg stays visually distinct from the
    // toolkit brand.
    tail_len = banner_font_effective()->width - 3
               - (2 + wcslen(TOOL_NAME) + 1 + wcslen(TOOL_SUBTOOL) + 1
                    + wcslen(TOOL_VERSION_TAG) + 2);
    if (tail_len < 3) {
        tail_len = 3;
    }
    for (i = 0; i < tail_len; i++) {
        tail[i] = cli_rule();
    }
    tail[tail_len] = L'\0';
    head[0] = head[1] = head[2] = cli_rule();
    head[3] = L'\0';

    {
        cli_span rule_spans[9];
        rule_spans[0].token = TK_MUTED;  rule_spans[0].bold = false; rule_spans[0].underline = false; rule_spans[0].text = head;
        rule_spans[1].token = TK_MUTED;  rule_spans[1].bold = false; rule_spans[1].underline = false; rule_spans[1].text = L"[ ";
        rule_spans[2].token = TK_BRAND;  rule_spans[2].bold = true;  rule_spans[2].underline = false; rule_spans[2].text = TOOL_NAME;
        rule_spans[3].token = TK_TEXT;   rule_spans[3].bold = false; rule_spans[3].underline = false; rule_spans[3].text = L" ";
        rule_spans[4].token = TK_ACTION; rule_spans[4].bold = true;  rule_spans[4].underline = false; rule_spans[4].text = TOOL_SUBTOOL;
        rule_spans[5].token = TK_TEXT;   rule_spans[5].bold = false; rule_spans[5].underline = false; rule_spans[5].text = L" ";
        rule_spans[6].token = TK_VALUE;  rule_spans[6].bold = true;  rule_spans[6].underline = false; rule_spans[6].text = TOOL_VERSION_TAG;
        rule_spans[7].token = TK_MUTED;  rule_spans[7].bold = false; rule_spans[7].underline = false; rule_spans[7].text = L" ]";
        rule_spans[8].token = TK_MUTED;  rule_spans[8].bold = false; rule_spans[8].underline = false; rule_spans[8].text = tail;
        emit_spans(which, rule_spans, 9);
    }
    (void)spans;

    for (k = 0; k < 4; k++) {
        size_t dots = 10 - wcslen(keys[k]);
        pos = 0;
        pos = cli_append(field, _countof(field), pos, L"  ");
        pos = cli_append(field, _countof(field), pos, keys[k]);
        pos = cli_append_char(field, _countof(field), pos, L' ');
        for (i = 0; i < dots; i++) {
            pos = cli_append_char(field, _countof(field), pos, L'.');
        }
        pos = cli_append_char(field, _countof(field), pos, L' ');
        field[pos] = L'\0';
        spans[0].token = TK_MUTED; spans[0].bold = false; spans[0].underline = false;
        spans[0].text = field;
        spans[1].token = tokens[k]; spans[1].bold = bold[k]; spans[1].underline = false;
        spans[1].text = values[k];
        emit_spans(which, spans, 2);
    }
}

// A: full banner, interactive patch runs on a console
static void print_banner_full(void)
{
    emit_art(0);
    emit_nfo(0);
}

// B: compact banner, ordinary console invocations (--hash, --list-builds)
static void print_banner_compact(void)
{
    emit_one(0, TK_BRAND, false, L"[ ripwned_ ]");
    emit_identity(0);
    emit_one(0, TK_TEXT, false, TOOL_DESC);
    emit_attribution(0);
}

// C: minimal, scriptable and redirected output
static void print_banner_minimal(void)
{
    print_line(L"%ls %ls", TOOL_NAME, TOOL_VERSION_TAG);
}

static void print_footer(void)
{
    emit_one(0, TK_BORDER, false, g_separator);
    emit_tagline(0);
}

static void print_version(void)
{
    if (g_cli.color[0]) {
        emit_identity(0);
    } else {
        print_line(L"%ls %ls", TOOL_NAME, TOOL_VERSION_TAG);
    }
}

// ---- progress: real per-site progress, console stderr only ----

static void progress_render(int done, int total)
{
    wchar_t buf[512];
    size_t pos = 0;
    int filled, i, pct;

    if (!g_cli.tty[1] || total <= 0) {
        return;
    }
    filled = (int)((int64_t)done * 24 / total);
    pct = done * 100 / total;
    buf[pos++] = L'\r';
    if (g_cli.color[1]) {
        pos = cli_sgr(buf, _countof(buf), pos, TK_BRAND, false, false);
    }
    for (i = 0; i < filled; i++) {
        pos = cli_append_char(buf, _countof(buf), pos, cli_fill());
    }
    if (g_cli.color[1]) {
        pos = cli_sgr(buf, _countof(buf), pos, TK_BORDER, false, false);
    }
    for (i = filled; i < 24; i++) {
        pos = cli_append_char(buf, _countof(buf), pos, cli_track());
    }
    if (g_cli.color[1]) {
        pos = cli_sgr(buf, _countof(buf), pos, TK_VALUE, false, false);
    }
    {
        int add = _snwprintf_s(buf + pos, _countof(buf) - pos, _TRUNCATE, L" %3d%%", pct);
        if (add > 0) {
            pos += (size_t)add;
        }
    }
    if (g_cli.color[1]) {
        pos = cli_reset(buf, _countof(buf), pos);
    }
    cli_write(1, buf, pos);
    g_progress = true;
}

static void progress_finish(void)
{
    if (g_progress) {
        cli_eol(1);
        g_progress = false;
    }
}

static void ascii_to_wide(const char* s, wchar_t* out, size_t cch)
{
    size_t i, n = strlen(s);

    if (n >= cch) {
        n = cch - 1;
    }
    for (i = 0; i < n; i++) {
        out[i] = (wchar_t)(unsigned char)s[i];
    }
    out[n] = L'\0';
}

static void to_hex(const uint8_t* bytes, size_t len, wchar_t* out, size_t cch)
{
    static const wchar_t digits[] = L"0123456789abcdef";
    size_t i;

    if (len * 2 + 1 > cch) {
        len = (cch - 1) / 2;
    }
    for (i = 0; i < len; i++) {
        out[2 * i] = digits[bytes[i] >> 4];
        out[2 * i + 1] = digits[bytes[i] & 0x0F];
    }
    out[2 * len] = L'\0';
}

// "<what>: error <code> - <system text>", without the trailing line break
static void set_error(wchar_t* err, size_t cch, const wchar_t* what, DWORD code)
{
    wchar_t* text = NULL;

    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM
                       | FORMAT_MESSAGE_IGNORE_INSERTS,
                   NULL, code, 0, (wchar_t*)&text, 0, NULL);
    if (text) {
        size_t n = wcslen(text);
        while (n > 0 && (text[n - 1] == L'\r' || text[n - 1] == L'\n' || text[n - 1] == L' ')) {
            text[--n] = L'\0';
        }
    }
    _snwprintf_s(err, cch, _TRUNCATE, L"%ls: error %lu%ls%ls", what, (unsigned long)code,
                 text ? L" - " : L"", text ? text : L"");
    if (text) {
        LocalFree(text);
    }
}

// ---- SHA-256 ----

typedef struct {
    uint32_t state[8];
    uint64_t bits;
    uint8_t  block[64];
    size_t   fill;
} sha256;

static const uint32_t g_sha256_k[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
};

static uint32_t rotr32(uint32_t x, unsigned n)
{
    return (x >> n) | (x << (32u - n));
}

static void sha256_block(sha256* s, const uint8_t* p)
{
    uint32_t w[64], a, b, c, d, e, f, g, h, t1, t2, s0, s1;
    unsigned i;

    for (i = 0; i < 16; i++) {
        w[i] = ((uint32_t)p[4 * i] << 24) | ((uint32_t)p[4 * i + 1] << 16)
             | ((uint32_t)p[4 * i + 2] << 8) | (uint32_t)p[4 * i + 3];
    }
    for (i = 16; i < 64; i++) {
        s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    a = s->state[0]; b = s->state[1]; c = s->state[2]; d = s->state[3];
    e = s->state[4]; f = s->state[5]; g = s->state[6]; h = s->state[7];

    for (i = 0; i < 64; i++) {
        s1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
        t1 = h + s1 + ((e & f) ^ (~e & g)) + g_sha256_k[i] + w[i];
        s0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        t2 = s0 + ((a & b) ^ (a & c) ^ (b & c));
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }

    s->state[0] += a; s->state[1] += b; s->state[2] += c; s->state[3] += d;
    s->state[4] += e; s->state[5] += f; s->state[6] += g; s->state[7] += h;
}

static void sha256_init(sha256* s)
{
    s->state[0] = 0x6a09e667; s->state[1] = 0xbb67ae85; s->state[2] = 0x3c6ef372; s->state[3] = 0xa54ff53a;
    s->state[4] = 0x510e527f; s->state[5] = 0x9b05688c; s->state[6] = 0x1f83d9ab; s->state[7] = 0x5be0cd19;
    s->bits = 0;
    s->fill = 0;
}

static void sha256_update(sha256* s, const uint8_t* data, size_t len)
{
    s->bits += (uint64_t)len * 8;
    while (len > 0) {
        size_t n = 64 - s->fill;
        if (n > len) {
            n = len;
        }
        memcpy(s->block + s->fill, data, n);
        s->fill += n;
        data += n;
        len -= n;
        if (s->fill == 64) {
            sha256_block(s, s->block);
            s->fill = 0;
        }
    }
}

static void sha256_final(sha256* s, uint8_t out[32])
{
    uint64_t bits = s->bits;
    uint8_t pad = 0x80, zero = 0, tail[8];
    unsigned i;

    sha256_update(s, &pad, 1);
    while (s->fill != 56) {
        sha256_update(s, &zero, 1);
    }
    for (i = 0; i < 8; i++) {
        tail[i] = (uint8_t)(bits >> (56 - 8 * i));
    }
    sha256_update(s, tail, sizeof(tail));

    for (i = 0; i < 8; i++) {
        out[4 * i] = (uint8_t)(s->state[i] >> 24);
        out[4 * i + 1] = (uint8_t)(s->state[i] >> 16);
        out[4 * i + 2] = (uint8_t)(s->state[i] >> 8);
        out[4 * i + 3] = (uint8_t)(s->state[i]);
    }
    SecureZeroMemory(s, sizeof(*s));
}

static bool sha256_file(const wchar_t* path, uint8_t digest[32], wchar_t* err, size_t err_cch)
{
    HANDLE file = CreateFileW(path, GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              NULL, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    uint8_t* buf;
    sha256 s;
    bool ok = true;

    if (file == INVALID_HANDLE_VALUE) {
        set_error(err, err_cch, L"CreateFileW", GetLastError());
        return false;
    }
    buf = (uint8_t*)malloc(HASH_CHUNK);
    if (!buf) {
        set_error(err, err_cch, L"malloc", ERROR_NOT_ENOUGH_MEMORY);
        CloseHandle(file);
        return false;
    }

    sha256_init(&s);
    for (;;) {
        DWORD got = 0;
        if (!ReadFile(file, buf, HASH_CHUNK, &got, NULL)) {
            set_error(err, err_cch, L"ReadFile", GetLastError());
            ok = false;
            break;
        }
        if (got == 0) {
            break;
        }
        sha256_update(&s, buf, got);
    }

    free(buf);
    CloseHandle(file);
    if (ok) {
        sha256_final(&s, digest);
    }
    return ok;
}

// ---- the patch table, parsed ----

typedef struct {
    uint32_t    rva;
    uint8_t     sets;
    const char* name;
    const char* patch_asm;
    const char* note;
    uint8_t     orig[PATCH_ORIG_MAX];
    uint8_t     patch[PATCH_PATCH_MAX];
    uint8_t     patched[PATCH_ORIG_MAX];   // what memory looks like after this tool wrote the site
    size_t      orig_len;
    size_t      patch_len;
} site;

typedef struct {
    const build_info* info;
    site sites[PATCH_SITES_MAX];
    int  site_count;
} build;

static registry g_registry;
static build*   g_table = NULL;
static size_t   g_build_count = 0;

static int hex_value(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static bool parse_hex(const char* hex, uint8_t* out, size_t cap, size_t* len)
{
    size_t n = strlen(hex), i;

    if (n == 0 || (n % 2) != 0 || (n / 2) > cap) {
        return false;
    }
    for (i = 0; i < n / 2; i++) {
        int hi = hex_value(hex[2 * i]), lo = hex_value(hex[2 * i + 1]);
        if (hi < 0 || lo < 0) {
            return false;
        }
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    *len = n / 2;
    return true;
}

static void table_free(void)
{
    free(g_table);
    g_table = NULL;
    g_build_count = 0;
    registry_free(&g_registry);
}

// A record the loader skipped: name the file and the reason, keep the rest.
static void registry_warn(const wchar_t* message, void* user)
{
    (void)user;
    print_err(L"[WARN] registry: %ls", message);
}

// Loads every <dir>\*.json record and parses it into an in-memory table that
// the rest of the engine can address by index. On any failure the registry is
// left empty and err (optional) carries a message.
static bool table_init(const wchar_t* dir, wchar_t* err, size_t err_cch)
{
    size_t b, i;

    if (!registry_load(dir, &g_registry, err, err_cch, registry_warn, NULL)) {
        return false;
    }

    g_table = (build*)calloc(g_registry.count, sizeof(build));
    if (!g_table) {
        if (err) _snwprintf_s(err, err_cch, _TRUNCATE, L"out of memory allocating patch table");
        registry_free(&g_registry);
        return false;
    }
    g_build_count = g_registry.count;

    for (b = 0; b < g_build_count; b++) {
        build* dst = &g_table[b];
        const build_info* src = &g_registry.builds[b];

        dst->info = src;
        dst->site_count = src->site_count;
        if (src->site_count <= 0 || src->site_count > PATCH_SITES_MAX) {
            if (err) _snwprintf_s(err, err_cch, _TRUNCATE,
                                  L"build %.16hs: site_count %d out of range",
                                  src->sha256_hex, src->site_count);
            table_free();
            return false;
        }
        for (i = 0; i < (size_t)src->site_count; i++) {
            site* s = &dst->sites[i];

            s->rva = src->sites[i].rva;
            s->sets = src->sites[i].sets;
            s->name = src->sites[i].name;
            s->patch_asm = src->sites[i].patch_asm;
            s->note = src->sites[i].note;
            if (!parse_hex(src->sites[i].orig, s->orig, PATCH_ORIG_MAX, &s->orig_len)
                || !parse_hex(src->sites[i].patch, s->patch, PATCH_PATCH_MAX, &s->patch_len)
                || s->patch_len > s->orig_len) {
                if (err) _snwprintf_s(err, err_cch, _TRUNCATE,
                                      L"build %.16hs: site %zu (%hs) has bad orig/patch hex",
                                      src->sha256_hex, i, s->name);
                table_free();
                return false;
            }
            memcpy(s->patched, s->patch, s->patch_len);
            memcpy(s->patched + s->patch_len, s->orig + s->patch_len, s->orig_len - s->patch_len);
        }
    }
    return true;
}

static const build* find_build_by_sha256(const wchar_t* hex)
{
    size_t b;
    wchar_t want[65];

    for (b = 0; b < g_build_count; b++) {
        ascii_to_wide(g_registry.builds[b].sha256_hex, want, _countof(want));
        if (_wcsicmp(want, hex) == 0) {
            return &g_table[b];
        }
    }
    return NULL;
}

static const build* find_build_by_header(uint32_t stamp, uint32_t size_of_image)
{
    size_t b;

    for (b = 0; b < g_build_count; b++) {
        if (g_registry.builds[b].time_date_stamp == stamp
            && g_registry.builds[b].size_of_image == size_of_image) {
            return &g_table[b];
        }
    }
    return NULL;
}

// ---- command line ----

typedef struct {
    DWORD        pid;        // 0: the one Telegram.exe that is running
    bool         all_sites;
    bool         check;      // read-only report
    bool         restore;    // write the original bytes back
    bool         force;      // skip the on-disk SHA-256 gate
    bool         list_builds; // print the registry and exit
    bool         version;    // -V / --version
    bool         tg_selected; // --tg: this (the Telegram) subtool was chosen
    const wchar_t* hash_path; // --hash
    const wchar_t* registry_dir; // --registry override; NULL uses the default search
} options;

// Help follows the Matrix Vector help layout: brand head, USAGE, OPTIONS,
// PROJECT. The options are the tool's real interface, nothing invented for
// the color scheme. which: 0 stdout (--help), 1 stderr (usage error).
static void print_help(int which)
{
    cli_span head[1] = { { TK_BRAND, true, false, L"ripwned_" } };
    cli_span usage_head[1] = { { TK_BRAND, true, false, L"USAGE:" } };
    cli_span options_head[1] = { { TK_BRAND, true, false, L"OPTIONS:" } };
    cli_span project_head[1] = { { TK_BRAND, true, false, L"PROJECT:" } };
    cli_span opt[2];
    cli_span proj[2];
    int i;

    static const wchar_t* const flags[] = {
        L"    --tg",
        L"    -h, --help", L"    -V, --version", L"    --no-color", L"    --ascii",
        L"    --color=<mode>", L"    --font <name>", L"    --all",
        L"    --check", L"    --restore", L"    --pid N", L"    --force",
        L"    --hash <file>", L"    --list-builds", L"    --registry DIR",
    };
    static const wchar_t* const means[] = {
        L"                 Select the Telegram subtool (required; every other mode flag",
        L"          Print help information",
        L"       Print version information",
        L"          Disable ANSI colors",
        L"             Render the banner rule and glyphs as plain ASCII",
        L"       Color: always, never or auto (default auto)",
        L"       Banner art: slant, elite or doom (default doom)",
        L"               Use every known site for the build instead of the",
        L"          Read-only: report the state of each site, write nothing",
        L"        Write the original bytes back over a patch",
        L"          Target that process (needed when more than one is running)",
        L"          Skip the SHA-256 of the on-disk image and key the build",
        L"       Print the SHA-256 of a Telegram.exe and name its build",
        L"       Print every record in the registry and exit",
        L"      Override the registry directory",
    };
    static const wchar_t* const cont[] = {
        L"                        below is a Telegram sub-flag and needs --tg)",
        NULL, NULL, NULL, NULL, NULL, NULL,
        L"                        default set; applies to --check and --restore too",
        NULL, NULL, NULL,
        L"                        on the PE header stamps and the bytes at the sites",
        NULL, NULL, NULL,
    };

    emit_spans(which, head, 1);
    emit_identity(which);
    emit_one(which, TK_TEXT, false, TOOL_DESC);
    emit_one(which, TK_TEXT, false, L"");
    emit_spans(which, usage_head, 1);
    emit_one(which, TK_TEXT, false, L"    " TOOL_INVOCATION L" [OPTIONS]");
    emit_one(which, TK_TEXT, false, L"    " TOOL_INVOCATION L" --hash <Telegram.exe> [--registry DIR]");
    emit_one(which, TK_TEXT, false, L"    " TOOL_INVOCATION L" --list-builds [--registry DIR]");
    emit_one(which, TK_TEXT, false, L"");
    emit_one(which, TK_TEXT, false, L"Rewrites the client-side \"Restrict saving content\" gates of a running");
    emit_one(which, TK_TEXT, false, L"Telegram Desktop x64 in its own memory. The file on disk is not touched.");
    emit_one(which, TK_TEXT, false, L"");
    emit_one(which, TK_TEXT, false, L"Build records are JSON files in <exe-dir>\\registry\\*.json (also found at");
    emit_one(which, TK_TEXT, false, L"<exe-dir>\\..\\registry\\ for the development layout). Unknown images are");
    emit_one(which, TK_TEXT, false, L"refused by default; use --force to key on the PE header stamps.");
    emit_one(which, TK_TEXT, false, L"");
    emit_spans(which, options_head, 1);
    for (i = 0; i < (int)_countof(flags); i++) {
        opt[0].token = TK_ACTION; opt[0].bold = false; opt[0].underline = false; opt[0].text = flags[i];
        opt[1].token = TK_TEXT;   opt[1].bold = false; opt[1].underline = false; opt[1].text = means[i];
        emit_spans(which, opt, 2);
        if (cont[i]) {
            emit_one(which, TK_TEXT, false, cont[i]);
        }
    }
    emit_one(which, TK_TEXT, false, L"");
    emit_spans(which, project_head, 1);
    proj[0].token = TK_MUTED; proj[0].bold = false; proj[0].underline = false;
    proj[1].token = TK_TEXT;  proj[1].bold = false; proj[1].underline = false;
    proj[0].text = L"    Author:  "; proj[1].text = TOOL_AUTHOR;
    emit_spans(which, proj, 2);
    proj[0].text = L"    Brand:   "; proj[1].text = TOOL_BRAND;
    emit_spans(which, proj, 2);
    proj[0].text = L"    Tool:    "; proj[1].text = TOOL_INVOCATION L" " TOOL_VERSION_TAG L" (ripwn.exe, --tg subtool)";
    emit_spans(which, proj, 2);
    emit_one(which, TK_INFO, false, TOOL_URL);
    emit_one(which, TK_TEXT, false, L"");
    emit_one(which, TK_MUTED, false, L"Exit codes: 0 ok, 1 usage, 2 system error, 3 validation failure (unknown");
    emit_one(which, TK_MUTED, false, L"build or unexpected bytes; nothing is written).");
}

static bool parse_pid(const wchar_t* text, DWORD* pid)
{
    wchar_t* end = NULL;
    unsigned long value;

    errno = 0;
    value = wcstoul(text, &end, 10);
    if (errno != 0 || end == text || *end != L'\0' || value == 0 || value > 0xFFFFFFFFul) {
        return false;
    }
    *pid = (DWORD)value;
    return true;
}

// 0 ok, 1 help requested, -1 usage error
static int parse_args(int argc, wchar_t** argv, options* o)
{
    int i;

    for (i = 1; i < argc; i++) {
        const wchar_t* a = argv[i];

        if (wcscmp(a, L"--tg") == 0) {
            // Toolkit mode selector: this binary is a single-tool build whose
            // only subtool is the Telegram patcher. Record the flag so wmain
            // can refuse an invocation that forgot to pick a tool. No-op in
            // the parser beyond that.
            o->tg_selected = true;
        } else if (wcscmp(a, L"--all") == 0) {
            o->all_sites = true;
        } else if (wcscmp(a, L"--check") == 0) {
            o->check = true;
        } else if (wcscmp(a, L"--restore") == 0) {
            o->restore = true;
        } else if (wcscmp(a, L"--force") == 0) {
            o->force = true;
        } else if (wcscmp(a, L"--list-builds") == 0) {
            o->list_builds = true;
        } else if (wcscmp(a, L"--no-color") == 0) {
            g_color_mode = COLOR_NEVER;      // cli_init already applied it
        } else if (wcsncmp(a, L"--color=", 8) == 0) {
            color_mode mode;
            if (!color_mode_parse(a + 8, &mode)) {
                print_err(L"[FAIL] --color needs one of: always, never, auto");
                return -1;
            }
            g_color_mode = mode;
        } else if (wcscmp(a, L"--ascii") == 0) {
            g_cli.ascii = true;
        } else if (wcscmp(a, L"--font") == 0) {
            if (++i >= argc || !banner_font_select(argv[i])) {
                print_err(L"[FAIL] --font needs one of: slant, elite, doom");
                return -1;
            }
        } else if (wcscmp(a, L"--help") == 0 || wcscmp(a, L"-h") == 0) {
            return 1;
        } else if (wcscmp(a, L"--version") == 0 || wcscmp(a, L"-V") == 0) {
            o->version = true;
        } else if (wcscmp(a, L"--pid") == 0) {
            if (++i >= argc || !parse_pid(argv[i], &o->pid)) {
                print_err(L"[FAIL] --pid needs a process id");
                return -1;
            }
        } else if (wcscmp(a, L"--hash") == 0) {
            if (++i >= argc) {
                print_err(L"[FAIL] --hash needs a file path");
                return -1;
            }
            o->hash_path = argv[i];
        } else if (wcscmp(a, L"--registry") == 0) {
            if (++i >= argc) {
                print_err(L"[FAIL] --registry needs a directory");
                return -1;
            }
            o->registry_dir = argv[i];
        } else {
            print_err(L"[FAIL] unknown argument: %ls", a);
            return -1;
        }
    }

    if (o->check && o->restore) {
        print_err(L"[FAIL] --check and --restore are mutually exclusive");
        return -1;
    }
    if (o->hash_path && (o->pid || o->all_sites || o->check || o->restore || o->force
                         || o->list_builds)) {
        print_err(L"[FAIL] --hash takes no other mode option");
        return -1;
    }
    if (o->list_builds && (o->pid || o->all_sites || o->check || o->restore || o->force)) {
        print_err(L"[FAIL] --list-builds takes no other mode option");
        return -1;
    }
    return 0;
}

// ---- process and memory ----

static bool read_memory(HANDLE process, uintptr_t addr, void* buf, size_t len)
{
    SIZE_T got = 0;

    return ReadProcessMemory(process, (LPCVOID)addr, buf, len, &got) && got == len;
}

static bool write_memory(HANDLE process, uintptr_t addr, const uint8_t* bytes, size_t len,
                         wchar_t* err, size_t err_cch)
{
    MEMORY_BASIC_INFORMATION mbi;
    DWORD old = 0, again = 0;
    SIZE_T put = 0;
    bool ok;

    if (!VirtualQueryEx(process, (LPCVOID)addr, &mbi, sizeof(mbi))) {
        set_error(err, err_cch, L"VirtualQueryEx", GetLastError());
        return false;
    }
    if (mbi.State != MEM_COMMIT || mbi.Protect == PAGE_NOACCESS || (mbi.Protect & PAGE_GUARD)) {
        _snwprintf_s(err, err_cch, _TRUNCATE, L"page at %016llX is not committed and readable (state %lu, protect %08lX)",
                     (unsigned long long)addr, (unsigned long)mbi.State, (unsigned long)mbi.Protect);
        return false;
    }

    // the gates live in .text, mapped execute-read; open the page for the
    // write and put its protection back whatever happens
    if (!VirtualProtectEx(process, (LPVOID)addr, len, PAGE_EXECUTE_READWRITE, &old)) {
        set_error(err, err_cch, L"VirtualProtectEx", GetLastError());
        return false;
    }
    ok = WriteProcessMemory(process, (LPVOID)addr, bytes, len, &put) && put == len;
    if (!ok) {
        set_error(err, err_cch, L"WriteProcessMemory", GetLastError());
    }
    if (!VirtualProtectEx(process, (LPVOID)addr, len, old, &again)) {
        if (ok) {
            set_error(err, err_cch, L"VirtualProtectEx (restore)", GetLastError());
            ok = false;
        }
    }
    FlushInstructionCache(process, (LPCVOID)addr, len);
    return ok;
}

typedef struct {
    HANDLE* items;
    size_t  count;
} thread_handles;

// Puts every thread back and closes the handles. Returns the number that
// could not be resumed; those threads are still suspended.
static size_t resume_threads(thread_handles* th)
{
    size_t i, stuck = 0;

    for (i = 0; i < th->count; i++) {
        if (ResumeThread(th->items[i]) == (DWORD)-1) {
            stuck++;
        }
        CloseHandle(th->items[i]);
    }
    free(th->items);
    th->items = NULL;
    th->count = 0;
    return stuck;
}

// 1: suspended and kept. 0: the thread was already gone. -1: it is still
// there and still running, which is why the caller must not write.
static int suspend_one(DWORD tid, thread_handles* th, wchar_t* err, size_t err_cch)
{
    HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT, FALSE, tid);
    HANDLE* more;
    DWORD code;

    if (!thread) {
        code = GetLastError();
        if (code == ERROR_INVALID_PARAMETER) {
            return 0;
        }
        set_error(err, err_cch, L"OpenThread", code);
        return -1;
    }
    if (SuspendThread(thread) == (DWORD)-1) {
        code = GetLastError();
        CloseHandle(thread);
        if (code == ERROR_INVALID_PARAMETER) {
            return 0;
        }
        set_error(err, err_cch, L"SuspendThread", code);
        return -1;
    }
    more = (HANDLE*)realloc(th->items, (th->count + 1) * sizeof(HANDLE));
    if (!more) {
        ResumeThread(thread);
        CloseHandle(thread);
        set_error(err, err_cch, L"realloc", ERROR_NOT_ENOUGH_MEMORY);
        return -1;
    }
    th->items = more;
    th->items[th->count++] = thread;
    return 1;
}

// Every thread of the target, suspended. A half-written instruction decoded
// by a running thread is an access violation, so the writes happen only while
// nothing in the target can execute.
static bool suspend_threads(DWORD pid, thread_handles* th, wchar_t* err, size_t err_cch)
{
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    THREADENTRY32 te;
    BOOL more;
    bool ok = true;

    th->items = NULL;
    th->count = 0;
    if (snap == INVALID_HANDLE_VALUE) {
        set_error(err, err_cch, L"CreateToolhelp32Snapshot", GetLastError());
        return false;
    }

    memset(&te, 0, sizeof(te));
    te.dwSize = sizeof(te);
    more = Thread32First(snap, &te);
    if (!more) {
        set_error(err, err_cch, L"Thread32First", GetLastError());
        ok = false;
    }
    while (ok && more) {
        if (te.th32OwnerProcessID == pid && suspend_one(te.th32ThreadID, th, err, err_cch) < 0) {
            ok = false;
            break;
        }
        more = Thread32Next(snap, &te);
    }

    CloseHandle(snap);
    if (!ok) {
        size_t stuck = resume_threads(th);
        if (stuck > 0) {
            wchar_t extra[96];
            _snwprintf_s(extra, _countof(extra), _TRUNCATE, L" ; %lu thread(s) could not be resumed",
                         (unsigned long)stuck);
            wcsncat_s(err, err_cch, extra, _TRUNCATE);
        }
    }
    return ok;
}

static int find_processes(const wchar_t* exe_name, DWORD* pids, int max)
{
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32W pe;
    int count = 0;

    if (snap == INVALID_HANDLE_VALUE) {
        return 0;
    }
    memset(&pe, 0, sizeof(pe));
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, exe_name) == 0 && count < max) {
                pids[count++] = pe.th32ProcessID;
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return count;
}

static bool get_main_module(HANDLE process, uintptr_t* base, DWORD* size, wchar_t* path, DWORD path_cch)
{
    HMODULE module = NULL;
    MODULEINFO info;
    DWORD needed = 0;

    // the first module EnumProcessModules returns is the executable itself
    if (!K32EnumProcessModules(process, &module, sizeof(module), &needed) || needed < sizeof(HMODULE)) {
        return false;
    }
    if (!K32GetModuleInformation(process, module, &info, sizeof(info))) {
        return false;
    }
    if (!K32GetModuleFileNameExW(process, module, path, path_cch)) {
        return false;
    }
    *base = (uintptr_t)info.lpBaseOfDll;
    *size = info.SizeOfImage;
    return true;
}

typedef struct {
    uint16_t machine;
    uint32_t time_date_stamp;
    uint32_t size_of_image;
} pe_header;

static bool read_pe_header(HANDLE process, uintptr_t base, pe_header* header)
{
    IMAGE_DOS_HEADER dos;
    IMAGE_NT_HEADERS64 nt;
    static const size_t nt_bytes = FIELD_OFFSET(IMAGE_NT_HEADERS64, OptionalHeader)
                                 + FIELD_OFFSET(IMAGE_OPTIONAL_HEADER64, SizeOfImage)
                                 + sizeof(DWORD);

    memset(&nt, 0, sizeof(nt));
    if (!read_memory(process, base, &dos, sizeof(dos))
        || dos.e_magic != IMAGE_DOS_SIGNATURE
        || dos.e_lfanew <= 0 || dos.e_lfanew > 0x10000
        || !read_memory(process, base + (uintptr_t)dos.e_lfanew, &nt, nt_bytes)
        || nt.Signature != IMAGE_NT_SIGNATURE) {
        return false;
    }
    header->machine = nt.FileHeader.Machine;
    header->time_date_stamp = nt.FileHeader.TimeDateStamp;
    header->size_of_image = nt.OptionalHeader.SizeOfImage;
    return true;
}

// ---- sites ----

typedef enum {
    SITE_ORIGINAL,
    SITE_PATCHED,
    SITE_UNEXPECTED,
    SITE_UNREADABLE
} site_state;

static const wchar_t* state_name(site_state state)
{
    switch (state) {
    case SITE_ORIGINAL:   return L"original";
    case SITE_PATCHED:    return L"patched";
    case SITE_UNEXPECTED: return L"UNEXPECTED";
    default:              return L"UNREADABLE";
    }
}

static site_state classify_site(HANDLE process, uintptr_t base, const site* s, uint8_t* current)
{
    if (!read_memory(process, base + s->rva, current, s->orig_len)) {
        return SITE_UNREADABLE;
    }
    if (memcmp(current, s->orig, s->orig_len) == 0) {
        return SITE_ORIGINAL;
    }
    if (memcmp(current, s->patched, s->orig_len) == 0) {
        return SITE_PATCHED;
    }
    return SITE_UNEXPECTED;
}

static void print_site(const site* s, site_state state, const uint8_t* current)
{
    wchar_t name[128], hex[2 * PATCH_ORIG_MAX + 1];

    ascii_to_wide(s->name, name, _countof(name));
    print_line(L"  %-10ls base+%08lX  %ls", state_name(state), (unsigned long)s->rva, name);
    if (state != SITE_UNREADABLE) {
        to_hex(current, s->orig_len, hex, _countof(hex));
        print_line(L"             in memory: %ls", hex);
    }
}

static void print_plan(const site* s)
{
    wchar_t asm_text[64], hex[2 * PATCH_PATCH_MAX + 1], note[160];

    ascii_to_wide(s->patch_asm, asm_text, _countof(asm_text));
    ascii_to_wide(s->note, note, _countof(note));
    to_hex(s->patch, s->patch_len, hex, _countof(hex));
    print_line(L"             would write %ls over the first %lu bytes (%ls)",
               hex, (unsigned long)s->patch_len, asm_text);
    print_line(L"             %ls", note);
}

static void print_restore_plan(const site* s)
{
    wchar_t hex[2 * PATCH_ORIG_MAX + 1];

    to_hex(s->orig, s->orig_len, hex, _countof(hex));
    print_line(L"             would write the original %lu bytes back: %ls",
               (unsigned long)s->orig_len, hex);
}

// ---- modes ----

static int run_hash(const wchar_t* path)
{
    uint8_t digest[32];
    wchar_t hex[65], err[512], label[160];
    const build* b;
    int i;

    if (!sha256_file(path, digest, err, _countof(err))) {
        print_err(L"[FAIL] %ls", err);
        return EXIT_SYSTEM;
    }
    to_hex(digest, sizeof(digest), hex, _countof(hex));
    print_line(L"%ls", path);
    print_line(L"sha256 %ls", hex);

    b = find_build_by_sha256(hex);
    if (!b) {
        print_err(L"[FAIL] not a known build; the patcher refuses it");
        return EXIT_VALIDATION;
    }
    ascii_to_wide(b->info->label, label, _countof(label));
    print_line(L"%ls", label);
    print_line(L"TimeDateStamp %08lX, SizeOfImage %08lX",
               (unsigned long)b->info->time_date_stamp, (unsigned long)b->info->size_of_image);
    for (i = 0; i < b->site_count; i++) {
        wchar_t name[128];
        ascii_to_wide(b->sites[i].name, name, _countof(name));
        print_line(L"  %ls base+%08lX  %ls",
                   (b->sites[i].sets & SITE_SET_DEFAULT) ? L"default" : L"--all  ",
                   (unsigned long)b->sites[i].rva, name);
    }
    return EXIT_OK;
}

typedef struct {
    const site* s;
    site_state  state;
    uint8_t     current[PATCH_ORIG_MAX];
} site_status;

// Suspending a thread stops it between two instructions. If that spot is
// strictly inside the bytes that are about to change, the thread would resume
// into the new code with part of the old instructions already done: for the
// dispatcher, right after its push rbx, straight into the new ret, with the
// saved rbx popped as a return address. A thread standing exactly at the
// start, or past the range, has done nothing of the sort and is safe.
// Returns how many threads stand inside a range that is about to be written.
static int threads_parked_inside(const thread_handles* th, uintptr_t base,
                                 const site_status* status, int selected, site_state wanted)
{
    int i, j, inside = 0;

    for (i = 0; i < (int)th->count; i++) {
        CONTEXT context;
        memset(&context, 0, sizeof(context));
        context.ContextFlags = CONTEXT_CONTROL;
        if (!GetThreadContext(th->items[i], &context)) {
            inside++;                     // cannot tell, so assume the worst
            continue;
        }
        for (j = 0; j < selected; j++) {
            uintptr_t start = base + status[j].s->rva;
            if (status[j].state != wanted
                && context.Rip > start
                && context.Rip < start + status[j].s->patch_len) {
                inside++;
                break;
            }
        }
    }
    return inside;
}

static int run_patch(const options* o)
{
    DWORD pids[16];
    int pid_count = 0, i, selected = 0, failed = 0;
    HANDLE process = NULL;
    uintptr_t base = 0;
    DWORD module_size = 0;
    wchar_t path[1024], err[512], hex[65], label[160];
    uint8_t digest[32];
    const build* b = NULL;
    pe_header header;
    site_status status[PATCH_SITES_MAX];
    site_state wanted;
    thread_handles threads;
    ULONGLONG t0;
    int result = EXIT_OK;

    memset(&threads, 0, sizeof(threads));
    memset(status, 0, sizeof(status));

    if (o->pid == 0) {
        pid_count = find_processes(PROCESS_NAME, pids, _countof(pids));
        if (pid_count == 0) {
            print_err(L"[FAIL] no %ls is running; start the client, then run this again", PROCESS_NAME);
            return EXIT_SYSTEM;
        }
        if (pid_count > 1) {
            print_err(L"[FAIL] %d processes are called %ls; pick one with --pid:", pid_count, PROCESS_NAME);
            for (i = 0; i < pid_count; i++) {
                print_err(L"  --pid %lu", (unsigned long)pids[i]);
            }
            return EXIT_USAGE;
        }
    } else {
        pids[0] = o->pid;
        pid_count = 1;
    }

    print_err(L"[INFO] opening %ls pid %lu", PROCESS_NAME, (unsigned long)pids[0]);
    process = OpenProcess(o->check ? ACCESS_READ : ACCESS_WRITE, FALSE, pids[0]);
    if (!process) {
        DWORD code = GetLastError();
        set_error(err, _countof(err), L"OpenProcess", code);
        print_err(L"[FAIL] %ls", err);
        if (code == ERROR_ACCESS_DENIED) {
            print_err(L"[INFO] run this from the same account and integrity level as %ls.", PROCESS_NAME);
        }
        return EXIT_SYSTEM;
    }

    if (!get_main_module(process, &base, &module_size, path, _countof(path))) {
        set_error(err, _countof(err), L"K32EnumProcessModules / K32GetModuleInformation", GetLastError());
        print_err(L"[FAIL] %ls", err);
        CloseHandle(process);
        return EXIT_SYSTEM;
    }
    print_line(L"[ TARGET ]");
    print_line(L"%ls pid %lu", PROCESS_NAME, (unsigned long)pids[0]);
    print_line(L"  image   %ls", path);
    print_line(L"  base    %016llX, SizeOfImage %08lX", (unsigned long long)base, (unsigned long)module_size);

    if (!read_pe_header(process, base, &header)) {
        print_err(L"[FAIL] the main module is not a PE image at its base; not patching");
        CloseHandle(process);
        return EXIT_VALIDATION;
    }
    if (header.machine != IMAGE_FILE_MACHINE_AMD64) {
        print_err(L"[FAIL] machine %04X is not x64; not patching", header.machine);
        CloseHandle(process);
        return EXIT_VALIDATION;
    }

    if (o->force) {
        b = find_build_by_header(header.time_date_stamp, header.size_of_image);
        print_line(L"  header  TimeDateStamp %08lX, SizeOfImage %08lX (--force: file hash not checked)",
                   (unsigned long)header.time_date_stamp, (unsigned long)header.size_of_image);
        if (!b) {
            print_err(L"[FAIL] no known build has those header stamps; not patching");
            CloseHandle(process);
            return EXIT_VALIDATION;
        }
    } else {
        if (!sha256_file(path, digest, err, _countof(err))) {
            print_err(L"[FAIL] %ls", err);
            CloseHandle(process);
            return EXIT_SYSTEM;
        }
        to_hex(digest, sizeof(digest), hex, _countof(hex));
        b = find_build_by_sha256(hex);
        print_line(L"  sha256  %ls", hex);
        if (!b) {
            print_err(L"[FAIL] not a known build; not patching");
            b = find_build_by_header(header.time_date_stamp, header.size_of_image);
            if (b) {
                ascii_to_wide(b->info->label, label, _countof(label));
                print_err(L"[INFO] the file on disk is not the image that is loaded, but the loaded image's");
                print_err(L"[INFO] header matches: %ls", label);
                print_err(L"[INFO] --force keys on the header stamps and the bytes at the sites instead");
            }
            CloseHandle(process);
            return EXIT_VALIDATION;
        }
        if (header.time_date_stamp != b->info->time_date_stamp
            || header.size_of_image != b->info->size_of_image) {
            print_err(L"[FAIL] the file matches a known build but the loaded header does not; not patching");
            CloseHandle(process);
            return EXIT_VALIDATION;
        }
    }

    ascii_to_wide(b->info->label, label, _countof(label));
    print_line(L"  build   %ls", label);
    if (o->check) {
        print_line(L"  mode    check (read-only), %ls", o->all_sites ? L"every site" : L"default set");
    } else if (o->restore) {
        print_line(L"  mode    restore (write the original bytes back), %ls", o->all_sites ? L"every site" : L"default set");
    } else {
        print_line(L"  mode    apply, %ls", o->all_sites ? L"every site" : L"default set (--all for every site)");
    }
    print_line(L"");
    print_line(L"[ EXECUTION ]");

    // pass one: read every selected site, write nothing yet
    print_err(L"[INFO] reading selected sites");
    for (i = 0; i < b->site_count; i++) {
        const site* s = &b->sites[i];
        if (!o->all_sites && !(s->sets & SITE_SET_DEFAULT)) {
            continue;
        }
        status[selected].s = s;
        status[selected].state = classify_site(process, base, s, status[selected].current);
        print_site(s, status[selected].state, status[selected].current);
        if (!o->check && status[selected].state == SITE_ORIGINAL) {
            print_plan(s);
        } else if (o->restore && status[selected].state == SITE_PATCHED) {
            print_restore_plan(s);
        }
        selected++;
    }

    for (i = 0; i < selected; i++) {
        if (status[i].state == SITE_UNEXPECTED || status[i].state == SITE_UNREADABLE) {
            failed++;
        }
    }
    if (failed > 0) {
        print_err(L"");
        print_err(L"[FAIL] %d of %d sites do not hold the bytes of this build; nothing was written.", failed, selected);
        CloseHandle(process);
        return EXIT_VALIDATION;
    }

    wanted = o->restore ? SITE_ORIGINAL : SITE_PATCHED;
    if (o->check) {
        print_line(L"");
        print_line(L"[ OK ]  checked %d sites; nothing was written.", selected);
        print_line(L"[SUCCESS] check completed.");
        CloseHandle(process);
        return EXIT_OK;
    }

    {
        int todo = 0, written = 0, attempt;
        size_t suspended, stuck;
        for (i = 0; i < selected; i++) {
            if (status[i].state != wanted) {
                todo++;
            }
        }
        if (todo == 0) {
            print_line(L"");
            print_line(L"[SKIP] all %d selected sites are already %ls; nothing to do.", selected, state_name(wanted));
            CloseHandle(process);
            return EXIT_OK;
        }

        // pass two: freeze the target, write, let it run again. A thread that
        // was caught inside a gate means: let everything run, then try again.
        t0 = GetTickCount64();
        print_err(L"[INFO] suspending target threads");
        for (attempt = 1;; attempt++) {
            if (!suspend_threads(pids[0], &threads, err, _countof(err))) {
                print_err(L"");
                print_err(L"[FAIL] %ls", err);
                print_err(L"[ABORTED] nothing was written.");
                CloseHandle(process);
                return EXIT_SYSTEM;
            }
            if (threads_parked_inside(&threads, base, status, selected, wanted) == 0) {
                break;
            }
            stuck = resume_threads(&threads);
            if (stuck > 0) {
                print_err(L"[WARN] %lu thread(s) could not be resumed and %ls may be frozen.",
                          (unsigned long)stuck, PROCESS_NAME);
                CloseHandle(process);
                return EXIT_SYSTEM;
            }
            if (attempt >= PARKED_RETRIES) {
                print_err(L"[FAIL] a thread was inside a gate on all %d tries; nothing was written.", attempt);
                CloseHandle(process);
                return EXIT_SYSTEM;
            }
            Sleep(1);
        }
        suspended = threads.count;
        print_err(L"[INFO] applying %ls", o->restore ? L"restore" : L"patch");
        for (i = 0; i < selected && result == EXIT_OK; i++) {
            const site* s = status[i].s;
            if (status[i].state == wanted) {
                continue;
            }
            if (!write_memory(process, base + s->rva, o->restore ? s->orig : s->patch,
                              o->restore ? s->orig_len : s->patch_len, err, _countof(err))) {
                progress_finish();
                print_err(L"");
                print_err(L"[FAIL] base+%08lX: %ls", (unsigned long)s->rva, err);
                result = EXIT_SYSTEM;
                break;
            }
            written++;
            progress_render(written, todo);
        }
        progress_finish();
        FlushInstructionCache(process, NULL, 0);
        stuck = resume_threads(&threads);
        print_line(L"");
        print_line(L"wrote %d of %d sites that needed it (%d selected), with %lu %ls suspended for %llu ms",
                   written, todo, selected, (unsigned long)suspended,
                   suspended == 1 ? L"thread" : L"threads",
                   (unsigned long long)(GetTickCount64() - t0));
        if (stuck > 0) {
            print_err(L"[WARN] %lu thread(s) could not be resumed and %ls may be frozen.",
                      (unsigned long)stuck, PROCESS_NAME);
            result = EXIT_SYSTEM;
        }
        if (attempt > 1) {
            print_line(L"needed %d attempts to catch %ls with no thread inside a gate.", attempt, PROCESS_NAME);
        }
    }

    if (result != EXIT_OK) {
        print_err(L"[FAIL] stopped before every selected site was in place; run --check to see what is there now.");
        CloseHandle(process);
        return result;
    }

    // pass three: read back what is there now
    print_err(L"[INFO] reading sites back");
    for (i = 0; i < selected; i++) {
        site_state now = classify_site(process, base, status[i].s, status[i].current);
        if (now != wanted) {
            print_err(L"[FAIL] base+%08lX reads back as %ls; expected %ls",
                      (unsigned long)status[i].s->rva, state_name(now), state_name(wanted));
            result = EXIT_VALIDATION;
        }
    }
    if (result == EXIT_OK) {
        print_line(L"[ OK ]  read back: all %d selected sites are %ls.", selected, state_name(wanted));
        print_line(L"[SUCCESS] %ls completed.", o->restore ? L"restore" : L"patch");
    }
    CloseHandle(process);
    return result;
}

// ---- registry discovery ----

static bool dir_exists(const wchar_t* path)
{
    DWORD attrs = GetFileAttributesW(path);
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY);
}

// Looks for the registry directory in this order:
//   1. --registry argument, if given
//   2. <exe-dir>\registry
//   3. <exe-dir>\..\registry  (dev layout: exe in bin\, registry one up)
// Writes the chosen path into `out` and returns true. On failure the error
// text names every path tried.
static bool resolve_registry_dir(const wchar_t* override_dir, wchar_t* out, size_t out_cch,
                                 wchar_t* err, size_t err_cch)
{
    wchar_t exe_path[MAX_PATH], exe_dir[MAX_PATH], candidate[MAX_PATH];
    DWORD got;
    wchar_t* last_sep;

    if (override_dir) {
        if (!dir_exists(override_dir)) {
            _snwprintf_s(err, err_cch, _TRUNCATE, L"--registry %ls: not a directory", override_dir);
            return false;
        }
        _snwprintf_s(out, out_cch, _TRUNCATE, L"%ls", override_dir);
        return true;
    }

    got = GetModuleFileNameW(NULL, exe_path, _countof(exe_path));
    if (got == 0 || got >= _countof(exe_path)) {
        _snwprintf_s(err, err_cch, _TRUNCATE, L"cannot determine the tool's own path");
        return false;
    }
    wcscpy_s(exe_dir, _countof(exe_dir), exe_path);
    last_sep = wcsrchr(exe_dir, L'\\');
    if (last_sep) *last_sep = L'\0';

    _snwprintf_s(candidate, _countof(candidate), _TRUNCATE, L"%ls\\registry", exe_dir);
    if (dir_exists(candidate)) {
        wcscpy_s(out, out_cch, candidate);
        return true;
    }
    _snwprintf_s(candidate, _countof(candidate), _TRUNCATE, L"%ls\\..\\registry", exe_dir);
    if (dir_exists(candidate)) {
        wcscpy_s(out, out_cch, candidate);
        return true;
    }

    _snwprintf_s(err, err_cch, _TRUNCATE,
                 L"no registry found: tried %ls\\registry and %ls\\..\\registry",
                 exe_dir, exe_dir);
    return false;
}

static int run_list_builds(void)
{
    size_t b;
    int i;

    print_line(L"%zu build record%ls loaded:", g_build_count, g_build_count == 1 ? L"" : L"s");
    print_line(L"");
    for (b = 0; b < g_build_count; b++) {
        const build* bu = &g_table[b];
        wchar_t sha[65], label[192], name[128];
        ascii_to_wide(bu->info->sha256_hex, sha, _countof(sha));
        ascii_to_wide(bu->info->label, label, _countof(label));
        print_line(L"  %ls", sha);
        print_line(L"    label         %ls", label);
        print_line(L"    TimeDateStamp %08lX  SizeOfImage %08lX",
                   (unsigned long)bu->info->time_date_stamp,
                   (unsigned long)bu->info->size_of_image);
        print_line(L"    %d site%ls:", bu->site_count, bu->site_count == 1 ? L"" : L"s");
        for (i = 0; i < bu->site_count; i++) {
            ascii_to_wide(bu->sites[i].name, name, _countof(name));
            print_line(L"      %-7ls base+%08lX  %ls",
                       (bu->sites[i].sets & SITE_SET_DEFAULT) ? L"default" : L"--all",
                       (unsigned long)bu->sites[i].rva, name);
        }
        print_line(L"");
    }
    return EXIT_OK;
}

int wmain(int argc, wchar_t** argv)
{
    options o;
    wchar_t dir[MAX_PATH], err[1024];
    int parsed, rc;
    LARGE_INTEGER q0, q1, freq;

    memset(&o, 0, sizeof(o));
    cli_init(argc, argv);
    parsed = parse_args(argc, argv, &o);
    if (parsed == 1) {
        print_help(0);
        return EXIT_OK;
    }
    if (parsed < 0) {
        print_err(L"");
        print_help(1);
        return EXIT_USAGE;
    }
    if (o.version) {
        print_version();
        return EXIT_OK;
    }

    // Toolkit gate: this is `ripwn`, and the only subtool shipped in the
    // binary is the Telegram patcher. The user must address it with --tg so
    // the toolkit surface stays honest about naming a tool for every run.
    if (!o.tg_selected) {
        print_err(L"[FAIL] no subtool selected: pass --tg to invoke the Telegram patcher");
        print_err(L"");
        print_help(1);
        return EXIT_USAGE;
    }

    if (!resolve_registry_dir(o.registry_dir, dir, _countof(dir), err, _countof(err))) {
        print_err(L"[FAIL] %ls", err);
        return EXIT_SYSTEM;
    }
    if (!table_init(dir, err, _countof(err))) {
        print_err(L"[FAIL] %ls", err);
        return EXIT_SYSTEM;
    }

    // Banner size follows the invocation context: A full for an interactive
    // patch run on a console, B compact for the other console modes, C
    // minimal once stdout is redirected or piped. --color=always asks for the
    // full presentation, so it counts as a console here.
    if (!g_cli.tty[0] && g_color_mode != COLOR_ALWAYS) {
        print_banner_minimal();
    } else if (o.list_builds || o.hash_path) {
        print_banner_compact();
    } else {
        print_banner_full();
    }

    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&q0);
    if (o.list_builds) {
        rc = run_list_builds();
    } else if (o.hash_path) {
        rc = run_hash(o.hash_path);
    } else {
        rc = run_patch(&o);
    }
    QueryPerformanceCounter(&q1);
    print_err(L"Elapsed: %llu ms",
              (unsigned long long)((q1.QuadPart - q0.QuadPart) * 1000 / freq.QuadPart));

    if (g_cli.tty[0] || g_color_mode == COLOR_ALWAYS) {
        print_footer();
    }
    table_free();
    return rc;
}
