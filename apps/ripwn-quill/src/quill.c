// ---- quill.c ----
// ripwn-quill - loveletter operator console (LLR1 control client).
//
// Purpose : terminal operator console for the loveletter team server. Speaks
//           the LLR1 control contract (SPEC.md section 4) over a unix socket
//           or loopback TCP; one-shot for agents, interactive for teammates.
// Usage   : ripwn-quill [--socket PATH | --tcp HOST:PORT] [--timeout SEC]
//                       [--color=auto|always|never] [--no-color] [--ascii]
//                       [--json] [<verb>...]
// Inputs  : one command line per request - argv words joined, or stdin lines.
// Outputs : reply payload on stdout, diagnostics and the banner on stderr;
//           --json emits exactly one object per reply and never colour.
// Exit    : 0 ok, 1 usage, 2 transport, 3 the server answered err.
// Case ID : reusable (lab draft 20261229-ripwn-quill)
// Tools   : C11; MSVC /std:c11 or gcc -std=c11; no third-party dependencies.
//
// Colour follows the ram_patcher presentation design (Matrix Vector CLI v1.0):
// same palette, same per-handle decision, same "results on stdout, diagnostics
// on stderr" split. The reply payload is painted at the print point only - the
// wire never carries escapes, and a piped stream stays byte-identical to what
// the server sent. Nothing here is shared with the telegram project: the
// palette is reimplemented locally on purpose.

#include <ctype.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET quill_sock;
#define QUILL_INVALID_SOCK INVALID_SOCKET
#define QUILL_HAS_UNIX_SOCKET 0
#else
#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
typedef int quill_sock;
#define QUILL_INVALID_SOCK (-1)
#define QUILL_HAS_UNIX_SOCKET 1
#endif

// ---- identity ---------------------------------------------------------

#define QUILL_NAME           "ripwn-quill"
#define QUILL_VERSION        "0.1.0"
#define QUILL_VERSION_TAG    "v" QUILL_VERSION
#define QUILL_DESC           "loveletter operator console"
#define QUILL_AUTHOR         "Crystub"
#define QUILL_BRAND          "ripwned"
#define QUILL_URL            "https://ripwned.rip"
#define QUILL_DEFAULT_SOCKET "/run/loveletter/control.sock"

// ---- limits (C11: enum, not constexpr - MSVC rejects constexpr in C) ---

enum {
    QUILL_EXIT_OK        = 0,
    QUILL_EXIT_USAGE     = 1,
    QUILL_EXIT_TRANSPORT = 2,
    QUILL_EXIT_SERVER    = 3
};

enum {
    QUILL_MAX_LINE    = 8192,        // request line cap, matches the server
    QUILL_MAX_HEADER  = 64,          // "LLR1 <status> <nbytes>\n"
    QUILL_MAX_PAYLOAD = 1 << 20,     // refuse a reply larger than 1 MiB
    QUILL_MAX_ARGS    = 4096
};

// ---- presentation: Matrix Vector CLI palette --------------------------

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
    { 42,  59,  50}    // BORDER     #2A3B32
};

typedef enum { COLOR_AUTO, COLOR_ALWAYS, COLOR_NEVER } color_mode;

typedef struct {
    bool       tty[2];      // per handle (0 stdout, 1 stderr): a console
    bool       color[2];    // per handle: the resolved colour decision
    bool       vt_failed;   // a console refused ENABLE_VIRTUAL_TERMINAL_PROCESSING
    bool       ascii;       // --ascii: decorative glyphs fall back to ASCII
    bool       json;        // --json: one object per reply, never colour
    color_mode mode;
} Cli;

typedef struct {
    const char* socket_path;
    const char* tcp_host;
    char        tcp_host_buf[64];   // the host half of --tcp, NUL terminated
    int         tcp_port;
    int         timeout_ms;
    bool        have_socket;
    bool        have_tcp;
} Options;

typedef struct {
    quill_sock sock;
    char*      rx;
    size_t     rx_cap;
    size_t     rx_len;
} Conn;

typedef struct {
    char   status[8];       // "ok" or "err"
    char*  payload;         // heap, NUL terminated
    size_t payload_len;
} Reply;

// ---- output -----------------------------------------------------------

static bool Cli_IsTty(int which)
{
#ifdef _WIN32
    HANDLE handle = GetStdHandle(which == 0 ? STD_OUTPUT_HANDLE : STD_ERROR_HANDLE);
    DWORD mode = 0;
    return handle != NULL && handle != INVALID_HANDLE_VALUE
        && GetConsoleMode(handle, &mode) != 0;
#else
    return isatty(which == 0 ? STDOUT_FILENO : STDERR_FILENO) != 0;
#endif
}

static bool Cli_StdinIsTty(void)
{
#ifdef _WIN32
    HANDLE handle = GetStdHandle(STD_INPUT_HANDLE);
    DWORD mode = 0;
    return handle != NULL && handle != INVALID_HANDLE_VALUE
        && GetConsoleMode(handle, &mode) != 0;
#else
    return isatty(STDIN_FILENO) != 0;
#endif
}

// Raw write, no line break. A console gets wide characters (so a legacy code
// page cannot mangle UTF-8); a redirected handle gets the UTF-8 bytes as they
// are, which is what keeps a piped stream byte-identical to the server's.
static void Cli_Write(const Cli* cli, int which, const char* text, size_t len)
{
    (void)cli;
    if (len == 0) {
        return;
    }
#ifdef _WIN32
    HANDLE out = GetStdHandle(which == 0 ? STD_OUTPUT_HANDLE : STD_ERROR_HANDLE);
    DWORD written = 0;
    if (out == NULL || out == INVALID_HANDLE_VALUE) {
        return;
    }
    if (cli->tty[which]) {
        wchar_t wide[8192];
        int n = MultiByteToWideChar(CP_UTF8, 0, text, (int)len, wide,
                                    (int)(sizeof wide / sizeof wide[0]));
        if (n > 0) {
            WriteConsoleW(out, wide, (DWORD)n, &written, NULL);
        }
        return;
    }
    WriteFile(out, text, (DWORD)len, &written, NULL);
#else
    FILE* stream = (which == 0) ? stdout : stderr;
    fwrite(text, 1, len, stream);
    fflush(stream);
#endif
}

static void Cli_Eol(const Cli* cli, int which)
{
    if (cli->tty[which]) {
        Cli_Write(cli, which, "\r\n", 2);
    } else {
        Cli_Write(cli, which, "\n", 1);
    }
}

static void Cli_Line(const Cli* cli, int which, const char* text)
{
    Cli_Write(cli, which, text, strlen(text));
    Cli_Eol(cli, which);
}

static void Cli_Printf(const Cli* cli, int which, const char* fmt, ...)
{
    char buf[2048];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    Cli_Line(cli, which, buf);
}

// One span: an SGR introducer in the token colour, the text, then a reset so
// nothing leaks into the shell. TK_TEXT without bold stays unescaped - body
// prose carries no token, and an escape per word is noise.
static void Cli_Span(const Cli* cli, int which, cli_token token, bool bold,
                     const char* text, size_t len)
{
    char seq[64];

    if (!cli->color[which] || (token == TK_TEXT && !bold)) {
        Cli_Write(cli, which, text, len);
        return;
    }
    snprintf(seq, sizeof seq, "\x1b[38;2;%u;%u;%um",
             (unsigned)g_rgb[token][0], (unsigned)g_rgb[token][1],
             (unsigned)g_rgb[token][2]);
    Cli_Write(cli, which, seq, strlen(seq));
    if (bold) {
        Cli_Write(cli, which, "\x1b[1m", 4);
    }
    Cli_Write(cli, which, text, len);
    Cli_Write(cli, which, "\x1b[0m", 4);
}

// ---- colour decision --------------------------------------------------

static bool Cli_ParseColor(const char* value, color_mode* out)
{
    if (strcmp(value, "auto") == 0) {
        *out = COLOR_AUTO;
        return true;
    }
    if (strcmp(value, "always") == 0) {
        *out = COLOR_ALWAYS;
        return true;
    }
    if (strcmp(value, "never") == 0) {
        *out = COLOR_NEVER;
        return true;
    }
    return false;
}

// NO_COLOR present and non-empty disables colour whatever its value; --no-color
// and --color=<mode> then override it in argv order.
static void Cli_Resolve(const Cli* cli, Cli* out)
{
    int which;

    out->mode = cli->mode;
    for (which = 0; which < 2; which++) {
        out->tty[which] = Cli_IsTty(which);
        out->color[which] = false;
        if (out->mode == COLOR_ALWAYS) {
            out->color[which] = true;         // forced: no console needed
        } else if (out->mode == COLOR_AUTO && out->tty[which]) {
#ifdef _WIN32
            HANDLE handle = GetStdHandle(which == 0 ? STD_OUTPUT_HANDLE : STD_ERROR_HANDLE);
            DWORD mode = 0;
            if (handle != NULL && handle != INVALID_HANDLE_VALUE
                && GetConsoleMode(handle, &mode) != 0) {
                out->color[which] = SetConsoleMode(handle, mode | 0x0004) != 0;
                if (!out->color[which]) {
                    out->vt_failed = true;
                }
            }
#else
            out->color[which] = true;
#endif
        }
    }
}

static void Cli_Init(Cli* cli, int argc, char** argv)
{
    int i;

    memset(cli, 0, sizeof *cli);
    cli->mode = COLOR_AUTO;
#ifdef _WIN32
    {
        char value[8];
        DWORD n = GetEnvironmentVariableA("NO_COLOR", value, (DWORD)sizeof value);
        if (n > 0) {
            cli->mode = COLOR_NEVER;
        }
    }
#else
    if (getenv("NO_COLOR") != NULL && getenv("NO_COLOR")[0] != '\0') {
        cli->mode = COLOR_NEVER;
    }
#endif
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--no-color") == 0) {
            cli->mode = COLOR_NEVER;
        } else if (strcmp(argv[i], "--ascii") == 0) {
            cli->ascii = true;
        } else if (strncmp(argv[i], "--color=", 8) == 0) {
            Cli_ParseColor(argv[i] + 8, &cli->mode);   // bad value: parse_args reports it
        } else if (strcmp(argv[i], "--json") == 0) {
            cli->json = true;
        }
    }
    Cli_Resolve(cli, cli);
    if (cli->vt_failed) {
        // say why there is no colour: a degraded console is not a bug
        Cli_Line(cli, 1, "[INFO] this console does not accept VT sequences; colors disabled");
    }
}

// ---- painting the reply at the print point ----------------------------

typedef struct {
    const char* tag;
    cli_token   token;
} paint_tag;

static const paint_tag g_tags[] = {
    { "[+]",     TK_SUCCESS },
    { "[ OK ]",  TK_SUCCESS },
    { "[-]",     TK_ERROR   },
    { "[FAIL]",  TK_ERROR   },
    { "[*]",     TK_INFO    },
    { "[INFO]",  TK_INFO    },
    { "[WARN]",  TK_WARNING },
    { "[=]",     TK_MUTED   },
    { "[]",      TK_MUTED   }
};

static bool Paint_Tag(const char* line, size_t len, cli_token* token, size_t* tag_len)
{
    size_t i;

    for (i = 0; i < sizeof g_tags / sizeof g_tags[0]; i++) {
        size_t n = strlen(g_tags[i].tag);
        if (len >= n && strncmp(line, g_tags[i].tag, n) == 0) {
            *token = g_tags[i].token;
            *tag_len = n;
            return true;
        }
    }
    return false;
}

static bool Paint_AllDigits(const char* word, size_t len)
{
    size_t i;

    if (len == 0) {
        return false;
    }
    for (i = 0; i < len; i++) {
        if (!isdigit((unsigned char)word[i])) {
            return false;
        }
    }
    return true;
}

static bool Paint_IsDigest(const char* word, size_t len)
{
    size_t i;

    if (len < 32) {
        return false;
    }
    for (i = 0; i < len; i++) {
        if (!isxdigit((unsigned char)word[i])) {
            return false;
        }
    }
    return true;
}

static bool Paint_IsPath(const char* word, size_t len)
{
    size_t i;

    for (i = 0; i < len; i++) {
        if (word[i] == '/') {
            return true;
        }
    }
    return len > 2 && word[1] == ':' && (word[2] == '\\' || word[2] == '/');
}

// Colour by what the value IS, so a new server line is painted without editing
// this function. Wrong colour is worse than no colour: anything unrecognised
// stays unescaped.
static cli_token Paint_Classify(const char* word, size_t len)
{
    if (Paint_IsDigest(word, len)) {
        return TK_MUTED;          // a digest is for copying, not reading
    }
    if (Paint_IsPath(word, len)) {
        return TK_PATH;
    }
    if (Paint_AllDigits(word, len)) {
        return TK_VALUE;
    }
    return TK_TEXT;
}

static bool Paint_IsKey(const char* word, size_t len)
{
    size_t i;

    if (len == 0 || len > 24) {
        return false;
    }
    for (i = 0; i < len; i++) {
        char c = word[i];
        if (!isalnum((unsigned char)c) && c != '_' && c != '-' && c != '.') {
            return false;
        }
    }
    return isalpha((unsigned char)word[0]) != 0;
}

static void Paint_Word(const Cli* cli, int which, const char* word, size_t len)
{
    const char* eq = (const char*)memchr(word, '=', len);
    size_t key_len;

    if (eq != NULL) {
        key_len = (size_t)(eq - word);
        if (Paint_IsKey(word, key_len)) {
            Cli_Span(cli, which, TK_MUTED, false, word, key_len);
            Cli_Write(cli, which, "=", 1);
            Cli_Span(cli, which, Paint_Classify(eq + 1, len - key_len - 1),
                     false, eq + 1, len - key_len - 1);
            return;
        }
    }
    Cli_Span(cli, which, Paint_Classify(word, len), false, word, len);
}

// One reply line: the leading level tag in its token, then words by type.
// The text is never rewritten - spans wrap it, separators pass through verbatim.
static void Paint_Line(const Cli* cli, int which, const char* line, size_t len)
{
    size_t i = 0;
    cli_token token = TK_TEXT;
    size_t tag_len = 0;

    if (!cli->color[which]) {
        Cli_Write(cli, which, line, len);
        return;
    }
    if (Paint_Tag(line, len, &token, &tag_len)) {
        Cli_Span(cli, which, token, true, line, tag_len);
        i = tag_len;
    }
    while (i < len) {
        size_t start;
        if (line[i] == ' ') {
            Cli_Write(cli, which, " ", 1);
            i++;
            continue;
        }
        start = i;
        while (i < len && line[i] != ' ') {
            i++;
        }
        Paint_Word(cli, which, line + start, i - start);
    }
}

// ---- transport --------------------------------------------------------

static bool Conn_Open(Conn* conn, const Options* opt, const Cli* cli)
{
    struct addrinfo hints;
    struct addrinfo* res = NULL;
    struct addrinfo* it = NULL;
    char port_text[16];
    int rc;

    memset(conn, 0, sizeof *conn);
    conn->sock = QUILL_INVALID_SOCK;

    if (opt->have_socket) {
#if QUILL_HAS_UNIX_SOCKET
        struct sockaddr_un addr;
        if (strlen(opt->socket_path) >= sizeof addr.sun_path) {
            Cli_Line(cli, 1, "[-] socket path too long");
            return false;
        }
        conn->sock = socket(AF_UNIX, SOCK_STREAM, 0);
        if (conn->sock == QUILL_INVALID_SOCK) {
            Cli_Printf(cli, 1, "[-] socket failed: %s", strerror(errno));
            return false;
        }
        memset(&addr, 0, sizeof addr);
        addr.sun_family = AF_UNIX;
        snprintf(addr.sun_path, sizeof addr.sun_path, "%s", opt->socket_path);
        if (connect(conn->sock, (struct sockaddr*)&addr, (int)sizeof addr) != 0) {
            Cli_Printf(cli, 1, "[-] connect %s failed: %s", opt->socket_path,
                       strerror(errno));
            return false;
        }
        return true;
#else
        Cli_Line(cli, 1, "[-] this build has no AF_UNIX; use --tcp HOST:PORT");
        return false;
#endif
    }

    snprintf(port_text, sizeof port_text, "%d", opt->tcp_port);
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    rc = getaddrinfo(opt->tcp_host, port_text, &hints, &res);
    if (rc != 0) {
        Cli_Printf(cli, 1, "[-] cannot resolve %s: %s", opt->tcp_host,
                   gai_strerror(rc));
        return false;
    }
    for (it = res; it != NULL; it = it->ai_next) {
        conn->sock = socket(it->ai_family, it->ai_socktype, it->ai_protocol);
        if (conn->sock == QUILL_INVALID_SOCK) {
            continue;
        }
        if (connect(conn->sock, it->ai_addr, (int)it->ai_addrlen) == 0) {
            break;
        }
#ifdef _WIN32
        closesocket(conn->sock);
#else
        close(conn->sock);
#endif
        conn->sock = QUILL_INVALID_SOCK;
    }
    freeaddrinfo(res);
    if (conn->sock == QUILL_INVALID_SOCK) {
        Cli_Printf(cli, 1, "[-] connect %s:%d failed", opt->tcp_host, opt->tcp_port);
        return false;
    }
    return true;
}

static void Conn_SetTimeout(Conn* conn, int timeout_ms)
{
#ifdef _WIN32
    DWORD ms = (DWORD)timeout_ms;
    setsockopt(conn->sock, SOL_SOCKET, SO_RCVTIMEO, (const char*)&ms, (int)sizeof ms);
    setsockopt(conn->sock, SOL_SOCKET, SO_SNDTIMEO, (const char*)&ms, (int)sizeof ms);
#else
    struct timeval tv;
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    setsockopt(conn->sock, SOL_SOCKET, SO_RCVTIMEO, &tv, (int)sizeof tv);
    setsockopt(conn->sock, SOL_SOCKET, SO_SNDTIMEO, &tv, (int)sizeof tv);
#endif
}

static void Conn_Close(Conn* conn)
{
    if (conn->sock != QUILL_INVALID_SOCK) {
#ifdef _WIN32
        closesocket(conn->sock);
#else
        close(conn->sock);
#endif
        conn->sock = QUILL_INVALID_SOCK;
    }
    free(conn->rx);
    conn->rx = NULL;
    conn->rx_cap = 0;
    conn->rx_len = 0;
}

static bool Conn_SendAll(Conn* conn, const char* data, size_t len)
{
    size_t sent = 0;

    while (sent < len) {
        int n = send(conn->sock, data + sent, (int)(len - sent), 0);
        if (n <= 0) {
            return false;
        }
        sent += (size_t)n;
    }
    return true;
}

static bool Conn_Fill(Conn* conn, size_t need)
{
    while (conn->rx_len < need) {
        int n;
        if (conn->rx_len == conn->rx_cap) {
            size_t cap = (conn->rx_cap == 0) ? 4096 : conn->rx_cap * 2;
            char* grown = (char*)realloc(conn->rx, cap);
            if (grown == NULL) {
                return false;
            }
            conn->rx = grown;
            conn->rx_cap = cap;
        }
        n = recv(conn->sock, conn->rx + conn->rx_len,
                 (int)(conn->rx_cap - conn->rx_len), 0);
        if (n <= 0) {
            return false;
        }
        conn->rx_len += (size_t)n;
    }
    return true;
}

// "LLR1 <status> <nbytes>\n" then exactly nbytes of payload. Length-prefixed so
// no payload content - task text included - can desync the client.
static bool Conn_ReadReply(Conn* conn, Reply* out, const Cli* cli)
{
    char header[QUILL_MAX_HEADER + 1];
    size_t header_len = 0;
    size_t scan = 0;
    size_t payload_len = 0;
    size_t consumed;
    char* payload;

    memset(out, 0, sizeof *out);
    for (;;) {
        for (; scan < conn->rx_len && scan < QUILL_MAX_HEADER; scan++) {
            if (conn->rx[scan] == '\n') {
                break;
            }
        }
        if (scan < conn->rx_len && conn->rx[scan] == '\n') {
            break;
        }
        if (scan >= QUILL_MAX_HEADER) {
            Cli_Line(cli, 1, "[-] reply header too long");
            return false;
        }
        if (!Conn_Fill(conn, conn->rx_len + 1)) {
            Cli_Line(cli, 1, "[-] connection closed while reading a reply header");
            return false;
        }
    }
    header_len = scan;
    memcpy(header, conn->rx, header_len);
    header[header_len] = '\0';
    if (strncmp(header, "LLR1 ", 5) != 0) {
        Cli_Printf(cli, 1, "[-] bad reply header '%s'", header);
        return false;
    }
    {
        char* status = header + 5;
        char* space = strchr(status, ' ');
        if (space == NULL) {
            Cli_Line(cli, 1, "[-] reply header has no payload size");
            return false;
        }
        *space = '\0';
        if (strlen(status) >= sizeof out->status) {
            Cli_Line(cli, 1, "[-] reply status too long");
            return false;
        }
        snprintf(out->status, sizeof out->status, "%s", status);
        payload_len = (size_t)strtoul(space + 1, NULL, 10);
    }
    if (payload_len > QUILL_MAX_PAYLOAD) {
        Cli_Printf(cli, 1, "[-] reply payload of %lu bytes exceeds the cap",
                   (unsigned long)payload_len);
        return false;
    }
    consumed = header_len + 1;
    if (!Conn_Fill(conn, consumed + payload_len)) {
        Cli_Line(cli, 1, "[-] connection closed mid-payload");
        return false;
    }
    payload = (char*)malloc(payload_len + 1);
    if (payload == NULL) {
        Cli_Line(cli, 1, "[-] out of memory");
        return false;
    }
    memcpy(payload, conn->rx + consumed, payload_len);
    payload[payload_len] = '\0';
    out->payload = payload;
    out->payload_len = payload_len;
    memmove(conn->rx, conn->rx + consumed + payload_len,
            conn->rx_len - (consumed + payload_len));
    conn->rx_len -= (consumed + payload_len);
    return true;
}

static void Reply_Free(Reply* reply)
{
    free(reply->payload);
    reply->payload = NULL;
    reply->payload_len = 0;
}

static bool Conn_Execute(Conn* conn, const char* line, Reply* out, const Cli* cli)
{
    char request[QUILL_MAX_LINE + 2];
    int n = snprintf(request, sizeof request, "%s\n", line);

    if (n < 0 || (size_t)n >= sizeof request) {
        Cli_Line(cli, 1, "[-] command line too long");
        return false;
    }
    if (!Conn_SendAll(conn, request, (size_t)n)) {
        Cli_Line(cli, 1, "[-] send failed");
        return false;
    }
    return Conn_ReadReply(conn, out, cli);
}

// ---- reply rendering --------------------------------------------------

static void Json_PrintReply(const Cli* cli, const Reply* reply)
{
    size_t i = 0;
    bool first = true;

    Cli_Write(cli, 0, "{\"status\":\"", 11);
    Cli_Write(cli, 0, reply->status, strlen(reply->status));
    Cli_Write(cli, 0, "\",\"lines\":[", 11);
    while (i < reply->payload_len) {
        size_t start = i;
        size_t j;
        while (i < reply->payload_len && reply->payload[i] != '\n') {
            i++;
        }
        if (!first) {
            Cli_Write(cli, 0, ",", 1);
        }
        first = false;
        Cli_Write(cli, 0, "\"", 1);
        for (j = start; j < i; j++) {
            unsigned char c = (unsigned char)reply->payload[j];
            if (c == '"' || c == '\\') {
                char esc[3];
                esc[0] = '\\';
                esc[1] = (char)c;
                esc[2] = '\0';
                Cli_Write(cli, 0, esc, 2);
            } else if (c < 0x20) {
                Cli_Printf(cli, 0, "\\u%04x", (unsigned)c);
            } else {
                Cli_Write(cli, 0, (const char*)&reply->payload[j], 1);
            }
        }
        Cli_Write(cli, 0, "\"", 1);
        if (i < reply->payload_len) {
            i++;                       // consume the newline
        }
    }
    Cli_Write(cli, 0, "]}", 2);
    Cli_Eol(cli, 0);
}

static void Quill_PrintReply(const Cli* cli, const Reply* reply)
{
    int which = (strcmp(reply->status, "ok") == 0) ? 0 : 1;
    size_t i = 0;

    if (cli->json) {
        Json_PrintReply(cli, reply);    // the result, whatever the status
        return;
    }
    while (i < reply->payload_len) {
        size_t start = i;
        while (i < reply->payload_len && reply->payload[i] != '\n') {
            i++;
        }
        Paint_Line(cli, which, reply->payload + start, i - start);
        Cli_Eol(cli, which);
        if (i < reply->payload_len) {
            i++;
        }
    }
}

// ---- banner -----------------------------------------------------------

static void Quill_Banner(const Cli* cli)
{
    const char* rule_char = cli->ascii ? "-" : "\xE2\x94\x80";   // U+2500

    if (cli->json) {
        return;                          // a machine stream gets no banner
    }
    if (!cli->tty[1]) {
        // context C: one line, plain, so a piped log stays greppable
        Cli_Printf(cli, 1, "%s %s - %s", QUILL_NAME, QUILL_VERSION_TAG, QUILL_DESC);
        return;
    }
    // context A/B: framed block, brand gradient on the name, border on the rule
    Cli_Span(cli, 1, TK_BRAND, true, "  " QUILL_NAME, strlen("  " QUILL_NAME));
    Cli_Span(cli, 1, TK_VALUE, false, " " QUILL_VERSION_TAG,
             strlen(" " QUILL_VERSION_TAG));
    Cli_Eol(cli, 1);
    {
        int i;
        for (i = 0; i < 44; i++) {
            Cli_Span(cli, 1, TK_BORDER, false, rule_char, strlen(rule_char));
        }
        Cli_Eol(cli, 1);
    }
    Cli_Span(cli, 1, TK_MUTED, false, "  " QUILL_DESC, strlen("  " QUILL_DESC));
    Cli_Eol(cli, 1);
    Cli_Span(cli, 1, TK_MUTED, false,
             "  Written by " QUILL_AUTHOR " - Published by " QUILL_BRAND,
             strlen("  Written by " QUILL_AUTHOR " - Published by " QUILL_BRAND));
    Cli_Eol(cli, 1);
}

static void Quill_Usage(const Cli* cli)
{
    Cli_Line(cli, 0, QUILL_NAME " " QUILL_VERSION_TAG " - " QUILL_DESC);
    Cli_Line(cli, 0, "");
    Cli_Line(cli, 0, "usage: " QUILL_NAME " [options] [<verb>...]");
    Cli_Line(cli, 0, "");
    Cli_Line(cli, 0, "  --socket PATH        control socket (default " QUILL_DEFAULT_SOCKET ")");
    Cli_Line(cli, 0, "  --tcp HOST:PORT      loopback control endpoint");
    Cli_Line(cli, 0, "  --timeout SEC        send/receive timeout (default 10)");
    Cli_Line(cli, 0, "  --color=MODE         auto | always | never (NO_COLOR honoured)");
    Cli_Line(cli, 0, "  --no-color           same as --color=never");
    Cli_Line(cli, 0, "  --ascii              ASCII glyphs instead of box drawing");
    Cli_Line(cli, 0, "  --json               one object per reply, never colour");
    Cli_Line(cli, 0, "  -h, --help           this text");
    Cli_Line(cli, 0, "  --version            version line");
    Cli_Line(cli, 0, "");
    Cli_Line(cli, 0, "verbs: sessions | task <sid|all> <text> | result <sid|all> |");
    Cli_Line(cli, 0, "       status | events [n] | log | help | quit");
    Cli_Line(cli, 0, "");
    Cli_Line(cli, 0, "exit: 0 ok, 1 usage, 2 transport, 3 the server answered err");
}

// ---- argument parsing -------------------------------------------------

static bool Args_Parse(int argc, char** argv, Options* opt, Cli* cli,
                       char* command, size_t command_cap, bool* have_command)
{
    int i;
    size_t used = 0;

    memset(opt, 0, sizeof *opt);
    opt->socket_path = QUILL_DEFAULT_SOCKET;
    opt->timeout_ms = 10000;
    *have_command = false;

    for (i = 1; i < argc; i++) {
        const char* arg = argv[i];

        if (strcmp(arg, "-h") == 0 || strcmp(arg, "--help") == 0) {
            Quill_Usage(cli);
            exit(QUILL_EXIT_OK);
        } else if (strcmp(arg, "--version") == 0) {
            Cli_Printf(cli, 0, "%s %s", QUILL_NAME, QUILL_VERSION_TAG);
            exit(QUILL_EXIT_OK);
        } else if (strcmp(arg, "--socket") == 0) {
            if (i + 1 >= argc) {
                Cli_Line(cli, 1, "[-] --socket needs a path");
                return false;
            }
            opt->socket_path = argv[++i];
            opt->have_socket = true;
        } else if (strcmp(arg, "--tcp") == 0) {
            const char* value;
            const char* colon;
            if (i + 1 >= argc) {
                Cli_Line(cli, 1, "[-] --tcp needs HOST:PORT");
                return false;
            }
            value = argv[++i];
            colon = strrchr(value, ':');
            if (colon == NULL || colon == value || colon[1] == '\0') {
                Cli_Printf(cli, 1, "[-] --tcp wants HOST:PORT, got '%s'", value);
                return false;
            }
            {
                size_t host_len = (size_t)(colon - value);
                if (host_len >= sizeof opt->tcp_host_buf) {
                    Cli_Printf(cli, 1, "[-] --tcp host too long in '%s'", value);
                    return false;
                }
                memcpy(opt->tcp_host_buf, value, host_len);
                opt->tcp_host_buf[host_len] = '\0';
                opt->tcp_host = opt->tcp_host_buf;
            }
            opt->tcp_port = atoi(colon + 1);
            if (opt->tcp_port <= 0 || opt->tcp_port > 65535) {
                Cli_Printf(cli, 1, "[-] --tcp port out of range in '%s'", value);
                return false;
            }
            {
                // the console is unauthenticated: refuse a non-loopback target
                struct in_addr addr;
                if (inet_pton(AF_INET, opt->tcp_host, &addr) == 1) {
                    uint32_t host_order = ntohl(addr.s_addr);
                    if ((host_order >> 24) != 127) {
                        Cli_Printf(cli, 1,
                                   "[-] --tcp refuses a non-loopback host (%s): the console is unauthenticated",
                                   opt->tcp_host);
                        return false;
                    }
                } else if (strcmp(opt->tcp_host, "localhost") != 0
                           && strcmp(opt->tcp_host, "::1") != 0) {
                    Cli_Printf(cli, 1,
                               "[-] --tcp host must be loopback (127.0.0.1, ::1 or localhost), got '%s'",
                               opt->tcp_host);
                    return false;
                }
            }
            opt->have_tcp = true;
        } else if (strcmp(arg, "--timeout") == 0) {
            if (i + 1 >= argc) {
                Cli_Line(cli, 1, "[-] --timeout needs a value in seconds");
                return false;
            }
            opt->timeout_ms = atoi(argv[++i]) * 1000;
            if (opt->timeout_ms <= 0) {
                Cli_Line(cli, 1, "[-] --timeout must be a positive number of seconds");
                return false;
            }
        } else if (strncmp(arg, "--color=", 8) == 0) {
            color_mode mode;
            if (!Cli_ParseColor(arg + 8, &mode)) {
                Cli_Printf(cli, 1, "[-] --color wants auto|always|never, got '%s'", arg + 8);
                return false;
            }
        } else if (strcmp(arg, "--no-color") == 0 || strcmp(arg, "--ascii") == 0
                   || strcmp(arg, "--json") == 0) {
            /* handled in Cli_Init */
        } else if (arg[0] == '-' && arg[1] != '\0') {
            Cli_Printf(cli, 1, "[-] unknown option '%s'", arg);
            return false;
        } else {
            size_t len = strlen(arg);
            if (used + len + 1 >= command_cap) {
                Cli_Line(cli, 1, "[-] command line too long");
                return false;
            }
            if (used > 0) {
                command[used++] = ' ';
            }
            memcpy(command + used, arg, len);
            used += len;
            command[used] = '\0';
            *have_command = true;
        }
    }
    if (opt->have_socket && opt->have_tcp) {
        Cli_Line(cli, 1, "[-] pick one of --socket / --tcp");
        return false;
    }
    if (!opt->have_tcp) {
        opt->have_socket = true;      // the default carrier
    }
    return true;
}

// ---- runs -------------------------------------------------------------

static int Quill_RunConsole(const Cli* cli, Conn* conn, bool prompt)
{
    char line[QUILL_MAX_LINE + 2];
    bool saw_err = false;

    for (;;) {
        Reply reply;
        size_t len;

        if (prompt) {
            Cli_Span(cli, 0, TK_ACTION, true, "quill> ", 7);
        }
        if (fgets(line, (int)sizeof line, stdin) == NULL) {
            break;
        }
        len = strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
            line[--len] = '\0';
        }
        if (len == 0) {
            continue;
        }
        if (!Conn_Execute(conn, line, &reply, cli)) {
            return QUILL_EXIT_TRANSPORT;
        }
        if (strcmp(reply.status, "ok") != 0) {
            saw_err = true;
        }
        Quill_PrintReply(cli, &reply);
        Reply_Free(&reply);
        if (strcmp(line, "quit") == 0 || strcmp(line, "exit") == 0) {
            break;
        }
    }
    return saw_err ? QUILL_EXIT_SERVER : QUILL_EXIT_OK;
}

int main(int argc, char** argv)
{
    Cli cli;
    Options opt;
    Conn conn;
    char command[QUILL_MAX_LINE + 1];
    bool have_command = false;
    int status = QUILL_EXIT_OK;
    bool prompt;

#ifdef _WIN32
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        fprintf(stderr, "[-] WSAStartup failed\n");
        return QUILL_EXIT_TRANSPORT;
    }
#endif

    Cli_Init(&cli, argc, argv);
    memset(&conn, 0, sizeof conn);
    conn.sock = QUILL_INVALID_SOCK;
    command[0] = '\0';

    if (!Args_Parse(argc, argv, &opt, &cli, command, sizeof command, &have_command)) {
        status = QUILL_EXIT_USAGE;
        goto cleanup;
    }

    Quill_Banner(&cli);

    if (!Conn_Open(&conn, &opt, &cli)) {
        status = QUILL_EXIT_TRANSPORT;
        goto cleanup;
    }
    Conn_SetTimeout(&conn, opt.timeout_ms);

    if (have_command) {
        Reply reply;
        if (!Conn_Execute(&conn, command, &reply, &cli)) {
            status = QUILL_EXIT_TRANSPORT;
            goto cleanup;
        }
        Quill_PrintReply(&cli, &reply);
        status = (strcmp(reply.status, "ok") == 0) ? QUILL_EXIT_OK : QUILL_EXIT_SERVER;
        Reply_Free(&reply);
        goto cleanup;
    }

    // No command on argv: a console when stdin is a terminal, a batch otherwise.
    prompt = Cli_StdinIsTty() && !cli.json;
    status = Quill_RunConsole(&cli, &conn, prompt);

cleanup:
    Conn_Close(&conn);
#ifdef _WIN32
    WSACleanup();
#endif
    return status;
}
