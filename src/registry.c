/**
 * registry.c - schema-1 JSON parser + loader for the patch record directory.
 *
 * Deliberately hand-rolled, no third-party JSON library. The schema is fixed
 * (see the registry/ directory for example JSON files) and all inputs are
 * files we control. The parser
 * accepts standard JSON: objects, arrays, strings with \" \\ \/ \n \r \t \b
 * \f \uXXXX escapes, integers, true/false/null. Floats, exponents, trailing
 * commas and C-style comments are rejected.
 *
 * Every string the registry hands back lives in `reg->arena`; freeing the
 * registry drops the lot.
 */

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "registry.h"

#define ARENA_INITIAL   (64u * 1024u)
#define MAX_JSON_BYTES  (1u << 24)          // 16 MiB; records are kilobytes

typedef struct {
    const char*     p;          // current cursor
    const char*     end;        // one past the last byte
    const wchar_t*  path;       // file the parser is working on, for errors
    wchar_t*        err;
    size_t          err_cch;
    registry*       reg;
    size_t          builds_cap; // capacity of reg->builds, tracked here
    bool            oom;        // an allocation failed: not the record's fault
} parser;

/* ---- arena ---- */

static bool arena_reserve(registry* reg, size_t more)
{
    size_t need, cap;
    void* n;

    if (reg->arena_cap - reg->arena_used >= more) {
        return true;
    }
    need = reg->arena_used + more;
    cap  = reg->arena_cap ? reg->arena_cap : ARENA_INITIAL;
    while (cap < need) {
        if (cap > (SIZE_MAX / 2)) {
            return false;
        }
        cap *= 2;
    }
    n = realloc(reg->arena, cap);
    if (!n) {
        return false;
    }
    reg->arena = n;
    reg->arena_cap = cap;
    return true;
}

static char* arena_dup(registry* reg, const char* bytes, size_t len)
{
    char* out;

    if (!arena_reserve(reg, len + 1)) {
        return NULL;
    }
    out = (char*)reg->arena + reg->arena_used;
    memcpy(out, bytes, len);
    out[len] = '\0';
    reg->arena_used += len + 1;
    return out;
}

/* ---- error reporting ---- */

static void parser_error(parser* ps, const wchar_t* msg)
{
    if (ps->err && ps->err_cch > 0) {
        _snwprintf_s(ps->err, ps->err_cch, _TRUNCATE, L"%ls: %ls", ps->path, msg);
    }
}

/* An allocation failed. Unlike a malformed record this is not the file's
 * fault: registry_load must fail instead of skipping the record. */
static bool parser_oom(parser* ps)
{
    ps->oom = true;
    parser_error(ps, L"out of memory");
    return false;
}

/* ---- lexer helpers ---- */

static bool at_end(parser* ps) { return ps->p >= ps->end; }

static void skip_ws(parser* ps)
{
    while (ps->p < ps->end) {
        char c = *ps->p;
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
            ps->p++;
        } else {
            break;
        }
    }
}

static bool consume(parser* ps, char c)
{
    skip_ws(ps);
    if (at_end(ps) || *ps->p != c) {
        return false;
    }
    ps->p++;
    return true;
}

static bool peek(parser* ps, char c)
{
    skip_ws(ps);
    return !at_end(ps) && *ps->p == c;
}

/* encodes code point as UTF-8, writes up to 4 bytes to out, returns the count */
static size_t utf8_encode(unsigned cp, char out[4])
{
    if (cp < 0x80) {
        out[0] = (char)cp;
        return 1;
    } else if (cp < 0x800) {
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    } else if (cp < 0x10000) {
        out[0] = (char)(0xE0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    out[0] = (char)(0xF0 | (cp >> 18));
    out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
    out[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

/* Reads a JSON string literal into a caller-managed scratch buffer and
 * returns its byte length (not including the terminator this writes). */
static bool read_string_raw(parser* ps, char** tmp, size_t* tmp_cap, size_t* out_len)
{
    size_t len = 0;
    unsigned high_surrogate = 0;

    skip_ws(ps);
    if (at_end(ps) || *ps->p != '"') {
        parser_error(ps, L"expected string");
        return false;
    }
    ps->p++;

    while (ps->p < ps->end && *ps->p != '"') {
        char buf[4];
        size_t need;
        char c = *ps->p;

        if (c == '\\') {
            char esc;
            if (ps->p + 1 >= ps->end) {
                parser_error(ps, L"stray backslash in string");
                return false;
            }
            esc = ps->p[1];
            ps->p += 2;
            switch (esc) {
            case '"':  buf[0] = '"';  need = 1; break;
            case '\\': buf[0] = '\\'; need = 1; break;
            case '/':  buf[0] = '/';  need = 1; break;
            case 'b':  buf[0] = '\b'; need = 1; break;
            case 'f':  buf[0] = '\f'; need = 1; break;
            case 'n':  buf[0] = '\n'; need = 1; break;
            case 'r':  buf[0] = '\r'; need = 1; break;
            case 't':  buf[0] = '\t'; need = 1; break;
            case 'u': {
                unsigned cp = 0;
                int i;
                if (ps->p + 4 > ps->end) {
                    parser_error(ps, L"truncated \\u escape");
                    return false;
                }
                for (i = 0; i < 4; i++) {
                    char h = ps->p[i];
                    int v;
                    if      (h >= '0' && h <= '9') v = h - '0';
                    else if (h >= 'a' && h <= 'f') v = h - 'a' + 10;
                    else if (h >= 'A' && h <= 'F') v = h - 'A' + 10;
                    else { parser_error(ps, L"bad \\u escape"); return false; }
                    cp = (cp << 4) | (unsigned)v;
                }
                ps->p += 4;
                if (cp >= 0xD800 && cp <= 0xDBFF) {
                    high_surrogate = cp;
                    continue;
                }
                if (cp >= 0xDC00 && cp <= 0xDFFF) {
                    if (!high_surrogate) {
                        parser_error(ps, L"stray low surrogate");
                        return false;
                    }
                    cp = 0x10000u + (((high_surrogate - 0xD800u) << 10) | (cp - 0xDC00u));
                    high_surrogate = 0;
                } else if (high_surrogate) {
                    parser_error(ps, L"unpaired high surrogate");
                    return false;
                }
                need = utf8_encode(cp, buf);
                break;
            }
            default:
                parser_error(ps, L"bad string escape");
                return false;
            }
        } else if ((unsigned char)c < 0x20) {
            parser_error(ps, L"control character in string");
            return false;
        } else {
            buf[0] = c;
            need = 1;
            ps->p++;
        }

        if (high_surrogate) {
            parser_error(ps, L"high surrogate without low");
            return false;
        }

        if (len + need + 1 > *tmp_cap) {
            size_t nc = (*tmp_cap ? *tmp_cap : 64);
            char* nb;
            while (nc < len + need + 1) {
                if (nc > SIZE_MAX / 2) { parser_error(ps, L"string too large"); return false; }
                nc *= 2;
            }
            nb = (char*)realloc(*tmp, nc);
            if (!nb) return parser_oom(ps);
            *tmp = nb;
            *tmp_cap = nc;
        }
        memcpy(*tmp + len, buf, need);
        len += need;
    }

    if (at_end(ps) || *ps->p != '"') {
        parser_error(ps, L"unterminated string");
        return false;
    }
    ps->p++;

    if (*tmp_cap == 0) {
        *tmp = (char*)malloc(1);
        if (!*tmp) return parser_oom(ps);
        *tmp_cap = 1;
    }
    (*tmp)[len] = '\0';
    *out_len = len;
    return true;
}

/* The scratch buffers below are single-threaded (the whole loader runs on
 * one thread). Declared file-static so each call reuses the growth. */
static char*  g_str_tmp = NULL;
static size_t g_str_cap = 0;
static char*  g_key_tmp = NULL;
static size_t g_key_cap = 0;

static bool read_string_to_arena(parser* ps, const char** out)
{
    size_t len = 0;
    char* copy;

    if (!read_string_raw(ps, &g_str_tmp, &g_str_cap, &len)) {
        return false;
    }
    copy = arena_dup(ps->reg, g_str_tmp, len);
    if (!copy) return parser_oom(ps);
    *out = copy;
    return true;
}

static bool read_key(parser* ps, const char** out_key, size_t* out_len)
{
    if (!read_string_raw(ps, &g_key_tmp, &g_key_cap, out_len)) return false;
    *out_key = g_key_tmp;
    return true;
}

/* Reads any JSON value and discards it; used to skip unknown keys. */
static bool skip_value(parser* ps);

static bool skip_string(parser* ps)
{
    skip_ws(ps);
    if (at_end(ps) || *ps->p != '"') { parser_error(ps, L"expected string"); return false; }
    ps->p++;
    while (ps->p < ps->end && *ps->p != '"') {
        if (*ps->p == '\\') {
            if (ps->p + 1 >= ps->end) { parser_error(ps, L"stray backslash"); return false; }
            ps->p += 2;
        } else {
            ps->p++;
        }
    }
    if (at_end(ps) || *ps->p != '"') { parser_error(ps, L"unterminated string"); return false; }
    ps->p++;
    return true;
}

static bool skip_literal(parser* ps, const char* word, size_t len)
{
    skip_ws(ps);
    if ((size_t)(ps->end - ps->p) < len || memcmp(ps->p, word, len) != 0) {
        parser_error(ps, L"bad literal");
        return false;
    }
    ps->p += len;
    return true;
}

static bool skip_number(parser* ps)
{
    skip_ws(ps);
    if (at_end(ps)) { parser_error(ps, L"expected number"); return false; }
    if (*ps->p == '-' || *ps->p == '+') ps->p++;
    while (ps->p < ps->end &&
           ((*ps->p >= '0' && *ps->p <= '9') || *ps->p == '.' ||
            *ps->p == 'e' || *ps->p == 'E' || *ps->p == '+' || *ps->p == '-')) {
        ps->p++;
    }
    return true;
}

static bool skip_array(parser* ps)
{
    if (!consume(ps, '[')) { parser_error(ps, L"expected ["); return false; }
    skip_ws(ps);
    if (peek(ps, ']')) { ps->p++; return true; }
    for (;;) {
        if (!skip_value(ps)) return false;
        skip_ws(ps);
        if (peek(ps, ',')) { ps->p++; continue; }
        if (peek(ps, ']')) { ps->p++; return true; }
        parser_error(ps, L"expected , or ]");
        return false;
    }
}

static bool skip_object(parser* ps)
{
    if (!consume(ps, '{')) { parser_error(ps, L"expected {"); return false; }
    skip_ws(ps);
    if (peek(ps, '}')) { ps->p++; return true; }
    for (;;) {
        if (!skip_string(ps)) return false;
        if (!consume(ps, ':')) { parser_error(ps, L"expected :"); return false; }
        if (!skip_value(ps)) return false;
        skip_ws(ps);
        if (peek(ps, ',')) { ps->p++; continue; }
        if (peek(ps, '}')) { ps->p++; return true; }
        parser_error(ps, L"expected , or }");
        return false;
    }
}

static bool skip_value(parser* ps)
{
    char c;
    skip_ws(ps);
    if (at_end(ps)) { parser_error(ps, L"unexpected end"); return false; }
    c = *ps->p;
    if (c == '{') return skip_object(ps);
    if (c == '[') return skip_array(ps);
    if (c == '"') return skip_string(ps);
    if (c == 't') return skip_literal(ps, "true", 4);
    if (c == 'f') return skip_literal(ps, "false", 5);
    if (c == 'n') return skip_literal(ps, "null", 4);
    return skip_number(ps);
}

/* Reads a non-negative integer (bare JSON number, no decimal, no exponent). */
static bool read_int(parser* ps, long long* out)
{
    long long sign = 1, v = 0;

    skip_ws(ps);
    if (at_end(ps)) { parser_error(ps, L"expected number"); return false; }
    if (*ps->p == '-') { sign = -1; ps->p++; }
    else if (*ps->p == '+') { ps->p++; }
    if (at_end(ps) || *ps->p < '0' || *ps->p > '9') { parser_error(ps, L"expected digit"); return false; }

    while (ps->p < ps->end && *ps->p >= '0' && *ps->p <= '9') {
        v = v * 10 + (*ps->p - '0');
        ps->p++;
    }
    if (ps->p < ps->end && (*ps->p == '.' || *ps->p == 'e' || *ps->p == 'E')) {
        parser_error(ps, L"fractional numbers not supported in this field");
        return false;
    }
    *out = sign * v;
    return true;
}

/* Reads a uint32 from either a bare JSON integer or a quoted "0xDEADBEEF"
 * / "12345" string. All the stamp/RVA/size fields in the schema use the
 * quoted hex form. */
static bool read_uint32_flexible(parser* ps, uint32_t* out)
{
    skip_ws(ps);
    if (at_end(ps)) { parser_error(ps, L"expected uint"); return false; }
    if (*ps->p == '"') {
        char buf[32];
        size_t len = 0;
        char* endp;
        unsigned long long v;

        ps->p++;
        while (ps->p < ps->end && *ps->p != '"') {
            if (len + 1 >= sizeof(buf)) { parser_error(ps, L"hex uint too long"); return false; }
            buf[len++] = *ps->p++;
        }
        if (at_end(ps) || *ps->p != '"') { parser_error(ps, L"unterminated hex uint"); return false; }
        ps->p++;
        buf[len] = '\0';
        v = strtoull(buf, &endp, 0);   /* 0 accepts a 0x prefix */
        if (*endp != '\0' || v > 0xFFFFFFFFull) { parser_error(ps, L"bad hex uint"); return false; }
        *out = (uint32_t)v;
        return true;
    }
    {
        long long v;
        if (!read_int(ps, &v)) return false;
        if (v < 0 || v > 0xFFFFFFFFLL) { parser_error(ps, L"uint out of range"); return false; }
        *out = (uint32_t)v;
        return true;
    }
}

/* ---- schema binding ---- */

static bool read_sets(parser* ps, uint8_t* out_bits)
{
    uint8_t bits = 0;
    char*  tmp = NULL;
    size_t cap = 0;
    bool ok = true;

    if (!consume(ps, '[')) { parser_error(ps, L"expected ["); return false; }
    skip_ws(ps);
    if (peek(ps, ']')) { ps->p++; *out_bits = 0; free(tmp); return true; }
    for (;;) {
        size_t len = 0;
        if (!read_string_raw(ps, &tmp, &cap, &len)) { ok = false; break; }
        if (strcmp(tmp, "default") == 0)  bits |= SITE_SET_DEFAULT;
        else if (strcmp(tmp, "all") == 0) bits |= SITE_SET_ALL;
        else { parser_error(ps, L"unknown set name"); ok = false; break; }
        skip_ws(ps);
        if (peek(ps, ',')) { ps->p++; continue; }
        if (peek(ps, ']')) { ps->p++; break; }
        parser_error(ps, L"expected , or ]");
        ok = false;
        break;
    }
    free(tmp);
    if (ok) *out_bits = bits;
    return ok;
}

static bool read_site(parser* ps, patch_site* s)
{
    bool have_rva = false, have_sets = false, have_orig = false, have_patch = false;
    const char* name_tmp = NULL, *asm_tmp = NULL, *note_tmp = NULL;

    memset(s, 0, sizeof(*s));
    if (!consume(ps, '{')) { parser_error(ps, L"expected { for site"); return false; }

    skip_ws(ps);
    if (peek(ps, '}')) { ps->p++; goto done; }

    for (;;) {
        const char* key;
        size_t key_len = 0;

        if (!read_key(ps, &key, &key_len)) return false;
        if (!consume(ps, ':')) { parser_error(ps, L"expected : after key"); return false; }

        if (strcmp(key, "rva") == 0) {
            if (!read_uint32_flexible(ps, &s->rva)) return false;
            have_rva = true;
        } else if (strcmp(key, "sets") == 0) {
            if (!read_sets(ps, &s->sets)) return false;
            have_sets = true;
        } else if (strcmp(key, "name") == 0) {
            if (!read_string_to_arena(ps, &name_tmp)) return false;
        } else if (strcmp(key, "patch_asm") == 0) {
            if (!read_string_to_arena(ps, &asm_tmp)) return false;
        } else if (strcmp(key, "note") == 0) {
            if (!read_string_to_arena(ps, &note_tmp)) return false;
        } else if (strcmp(key, "orig") == 0) {
            if (!read_string_to_arena(ps, &s->orig)) return false;
            have_orig = true;
        } else if (strcmp(key, "patch") == 0) {
            if (!read_string_to_arena(ps, &s->patch)) return false;
            have_patch = true;
        } else {
            if (!skip_value(ps)) return false;
        }

        skip_ws(ps);
        if (peek(ps, ',')) { ps->p++; continue; }
        if (peek(ps, '}')) { ps->p++; break; }
        parser_error(ps, L"expected , or } in site");
        return false;
    }

done:
    if (!have_rva)   { parser_error(ps, L"site missing rva");   return false; }
    if (!have_orig)  { parser_error(ps, L"site missing orig");  return false; }
    if (!have_patch) { parser_error(ps, L"site missing patch"); return false; }
    if (!have_sets)  s->sets = SITE_SET_DEFAULT | SITE_SET_ALL;
    s->name      = name_tmp ? name_tmp : "(unnamed site)";
    s->patch_asm = asm_tmp  ? asm_tmp  : "";
    s->note      = note_tmp ? note_tmp : "";
    return true;
}

static bool read_pe_block(parser* ps, uint32_t* stamp, uint32_t* soi)
{
    bool have_stamp = false, have_soi = false;

    if (!consume(ps, '{')) { parser_error(ps, L"expected { for pe"); return false; }
    skip_ws(ps);
    if (peek(ps, '}')) { ps->p++; goto done; }

    for (;;) {
        const char* key;
        size_t key_len = 0;

        if (!read_key(ps, &key, &key_len)) return false;
        if (!consume(ps, ':')) { parser_error(ps, L"expected : after pe key"); return false; }

        if (strcmp(key, "time_date_stamp") == 0) {
            if (!read_uint32_flexible(ps, stamp)) return false;
            have_stamp = true;
        } else if (strcmp(key, "size_of_image") == 0) {
            if (!read_uint32_flexible(ps, soi)) return false;
            have_soi = true;
        } else {
            if (!skip_value(ps)) return false;
        }

        skip_ws(ps);
        if (peek(ps, ',')) { ps->p++; continue; }
        if (peek(ps, '}')) { ps->p++; break; }
        parser_error(ps, L"expected , or } in pe");
        return false;
    }
done:
    if (!have_stamp) { parser_error(ps, L"pe.time_date_stamp missing"); return false; }
    if (!have_soi)   { parser_error(ps, L"pe.size_of_image missing"); return false; }
    return true;
}

static bool read_record(parser* ps, build_info* b)
{
    bool have_sha = false, have_pe = false, have_schema = false;
    int   site_count = 0;

    memset(b, 0, sizeof(*b));

    if (!consume(ps, '{')) { parser_error(ps, L"expected top-level {"); return false; }

    for (;;) {
        const char* key;
        size_t key_len = 0;

        skip_ws(ps);
        if (peek(ps, '}')) { ps->p++; break; }
        if (!read_key(ps, &key, &key_len)) return false;
        if (!consume(ps, ':')) { parser_error(ps, L"expected : after top-level key"); return false; }

        if (strcmp(key, "schema") == 0) {
            uint32_t version = 0;
            if (!read_uint32_flexible(ps, &version)) return false;
            if (version != REGISTRY_SCHEMA_VERSION) {
                wchar_t msg[96];
                _snwprintf_s(msg, _countof(msg), _TRUNCATE,
                             L"unsupported schema %lu (this loader reads schema %d)",
                             (unsigned long)version, REGISTRY_SCHEMA_VERSION);
                parser_error(ps, msg);
                return false;
            }
            have_schema = true;
        } else if (strcmp(key, "image_sha256") == 0) {
            if (!read_string_to_arena(ps, &b->sha256_hex)) return false;
            if (strlen(b->sha256_hex) != 64) { parser_error(ps, L"image_sha256 must be 64 hex chars"); return false; }
            have_sha = true;
        } else if (strcmp(key, "label") == 0) {
            if (!read_string_to_arena(ps, &b->label)) return false;
        } else if (strcmp(key, "pe") == 0) {
            if (!read_pe_block(ps, &b->time_date_stamp, &b->size_of_image)) return false;
            have_pe = true;
        } else if (strcmp(key, "sites") == 0) {
            if (!consume(ps, '[')) { parser_error(ps, L"expected [ for sites"); return false; }
            skip_ws(ps);
            if (peek(ps, ']')) { ps->p++; }
            else {
                for (;;) {
                    if (site_count >= PATCH_SITES_MAX) { parser_error(ps, L"too many sites for this build"); return false; }
                    if (!read_site(ps, &b->sites[site_count])) return false;
                    site_count++;
                    skip_ws(ps);
                    if (peek(ps, ',')) { ps->p++; continue; }
                    if (peek(ps, ']')) { ps->p++; break; }
                    parser_error(ps, L"expected , or ] in sites");
                    return false;
                }
            }
        } else {
            if (!skip_value(ps)) return false;
        }

        skip_ws(ps);
        if (peek(ps, ',')) { ps->p++; continue; }
        if (peek(ps, '}')) { ps->p++; break; }
        parser_error(ps, L"expected , or } at top level");
        return false;
    }

    if (!have_schema) { parser_error(ps, L"schema missing"); return false; }
    if (!have_sha) { parser_error(ps, L"image_sha256 missing"); return false; }
    if (!have_pe)  { parser_error(ps, L"pe block missing"); return false; }
    if (site_count <= 0) { parser_error(ps, L"sites list is empty"); return false; }
    if (!b->label) b->label = "(unlabeled build)";

    b->site_count = site_count;
    return true;
}

/* ---- file I/O ---- */

static bool read_entire_file(const wchar_t* path, char** out, size_t* out_len)
{
    HANDLE f;
    LARGE_INTEGER sz;
    DWORD got;
    char* buf;

    f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                    FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return false;
    if (!GetFileSizeEx(f, &sz) || sz.QuadPart > MAX_JSON_BYTES) {
        CloseHandle(f);
        return false;
    }

    buf = (char*)malloc((size_t)sz.QuadPart + 1);
    if (!buf) { CloseHandle(f); return false; }

    if (!ReadFile(f, buf, (DWORD)sz.QuadPart, &got, NULL) || got != (DWORD)sz.QuadPart) {
        free(buf); CloseHandle(f); return false;
    }
    buf[got] = '\0';
    CloseHandle(f);

    /* strip a UTF-8 BOM if present */
    if (got >= 3 && (unsigned char)buf[0] == 0xEF
                 && (unsigned char)buf[1] == 0xBB
                 && (unsigned char)buf[2] == 0xBF) {
        memmove(buf, buf + 3, got - 3 + 1);
        got -= 3;
    }
    *out = buf;
    *out_len = got;
    return true;
}

/* grows reg->builds to hold at least `want` items; cap stored in *cap */
static bool reserve_builds(registry* reg, size_t* cap, size_t want)
{
    size_t n;
    build_info* nb;

    if (*cap >= want) return true;
    n = *cap ? *cap : 4;
    while (n < want) {
        if (n > SIZE_MAX / 2) return false;
        n *= 2;
    }
    nb = (build_info*)realloc(reg->builds, n * sizeof(build_info));
    if (!nb) return false;
    reg->builds = nb;
    *cap = n;
    return true;
}

/* Scan `dir` for *.json records and append each usable one to `out`.
 *
 * Returns false only on a fatal error (OOM). A missing or empty directory,
 * individual bad records, and duplicates stay "soft": the caller gets a
 * warning (when supplied) and keeps going. The final "no records anywhere"
 * decision is made by registry_load after every pass has had its chance.
 */
static bool scan_dir_for_records(const wchar_t* dir,
                                 registry* out, size_t* builds_cap,
                                 wchar_t* err, size_t err_cch,
                                 registry_warn_fn warn, void* warn_user)
{
    WIN32_FIND_DATAW fd;
    HANDLE find;
    wchar_t pattern[MAX_PATH], path[MAX_PATH], perr[512];
    int n;

    n = _snwprintf_s(pattern, _countof(pattern), _TRUNCATE, L"%ls\\*.json", dir);
    if (n < 0) {
        if (warn) {
            wchar_t msg[MAX_PATH + 64];
            _snwprintf_s(msg, _countof(msg), _TRUNCATE,
                         L"registry subdirectory path too long: %ls", dir);
            warn(msg, warn_user);
        }
        return true;
    }

    find = FindFirstFileW(pattern, &fd);
    if (find == INVALID_HANDLE_VALUE) return true;   /* empty or absent — soft */

    do {
        char*  text;
        size_t text_len;
        parser ps;
        build_info bi;
        size_t i;
        bool dup;

        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;

        _snwprintf_s(path, _countof(path), _TRUNCATE, L"%ls\\%ls", dir, fd.cFileName);
        if (!read_entire_file(path, &text, &text_len)) {
            wchar_t msg[MAX_PATH + 64];
            _snwprintf_s(msg, _countof(msg), _TRUNCATE,
                         L"%ls: cannot read the file (error %lu)", path, (unsigned long)GetLastError());
            if (warn) warn(msg, warn_user);
            continue;
        }

        perr[0] = L'\0';
        memset(&ps, 0, sizeof(ps));
        ps.p = text; ps.end = text + text_len;
        ps.path = path; ps.err = perr; ps.err_cch = _countof(perr); ps.reg = out;

        if (!read_record(&ps, &bi)) {
            free(text);
            if (ps.oom) {
                if (err) _snwprintf_s(err, err_cch, _TRUNCATE, L"%ls", perr);
                FindClose(find);
                return false;
            }
            if (warn) warn(perr[0] ? perr : L"record could not be parsed", warn_user);
            continue;
        }
        free(text);

        dup = false;
        for (i = 0; i < out->count; i++) {
            if (_stricmp(out->builds[i].sha256_hex, bi.sha256_hex) == 0) {
                dup = true;
                break;
            }
        }
        if (dup) {
            wchar_t msg[MAX_PATH + 64];
            _snwprintf_s(msg, _countof(msg), _TRUNCATE,
                         L"%ls: image_sha256 duplicates a record already loaded", path);
            if (warn) warn(msg, warn_user);
            continue;
        }

        if (!reserve_builds(out, builds_cap, out->count + 1)) {
            if (err) _snwprintf_s(err, err_cch, _TRUNCATE, L"out of memory growing registry");
            FindClose(find);
            return false;
        }
        out->builds[out->count++] = bi;
    } while (FindNextFileW(find, &fd));
    FindClose(find);
    return true;
}

/* Scratch-buffer cleanup used by both the success and the OOM paths of
 * registry_load; the loader's string lexer caches these across files. */
static void release_scratch(void)
{
    free(g_str_tmp); g_str_tmp = NULL; g_str_cap = 0;
    free(g_key_tmp); g_key_tmp = NULL; g_key_cap = 0;
}

bool registry_load(const wchar_t* dir, registry* out,
                   wchar_t* err, size_t err_cch,
                   registry_warn_fn warn, void* warn_user)
{
    WIN32_FIND_DATAW fd;
    HANDLE find;
    wchar_t pattern[MAX_PATH], subdir[MAX_PATH];
    size_t  builds_cap = 0;

    memset(out, 0, sizeof(*out));

    /* Pass 1: the directory itself (backwards-compatible flat layout). */
    if (!scan_dir_for_records(dir, out, &builds_cap, err, err_cch, warn, warn_user)) {
        registry_free(out);
        release_scratch();
        return false;
    }

    /* Pass 2: one subdirectory level (module-per-subdir layout --
     * JSON files under registry/telegram, registry/<other>, etc.). A
     * missing root is fine here too; the final count-is-zero check
     * below is authoritative. */
    if (_snwprintf_s(pattern, _countof(pattern), _TRUNCATE, L"%ls\\*", dir) >= 0) {
        find = FindFirstFileW(pattern, &fd);
        if (find != INVALID_HANDLE_VALUE) {
            do {
                if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
                if (wcscmp(fd.cFileName, L".") == 0 ||
                    wcscmp(fd.cFileName, L"..") == 0) continue;
                if (_snwprintf_s(subdir, _countof(subdir), _TRUNCATE,
                                 L"%ls\\%ls", dir, fd.cFileName) < 0) continue;
                if (!scan_dir_for_records(subdir, out, &builds_cap,
                                          err, err_cch, warn, warn_user)) {
                    FindClose(find);
                    registry_free(out);
                    release_scratch();
                    return false;
                }
            } while (FindNextFileW(find, &fd));
            FindClose(find);
        }
    }

    release_scratch();

    if (out->count == 0) {
        if (err) _snwprintf_s(err, err_cch, _TRUNCATE,
                              L"no usable registry records in %ls "
                              L"(checked root and immediate subdirectories)",
                              dir);
        registry_free(out);
        return false;
    }
    return true;
}

void registry_free(registry* reg)
{
    if (!reg) return;
    free(reg->arena);
    free(reg->builds);
    memset(reg, 0, sizeof(*reg));
}
