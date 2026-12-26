/*
 * PlayWizard101: installs, updates and starts Wizard101 inside Madeira on an iPhone.
 *
 * It asks KingsIsle's patch server which files make up the current game, downloads the ones that
 * are missing or changed from the address that server names, and starts the game client, which
 * shows its own login screen. It never sees a username or password.
 *
 * In Steam's copy of the game, Valve's client starts this program in place of KingsIsle's 32-bit
 * launcher (Madeira's "Steam starts"). It then works on that copy, takes updates from KingsIsle's
 * Steam server and starts the client as the Steam version. Steam accounts are refused without that.
 *
 * Plain Win32 and Winsock in one file: Madeira translates x86-64 code, and a C program with no
 * runtime of its own is the simplest thing to ask of it.
 *
 *   PlayWizard101.exe [--dir D] [--patch-server HOST:PORT] [--full] [--check] [--no-launch] [client arguments]
 */
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0A00
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DEFAULT_SERVER "patch.us.wizard101.com:12500" /* the Windows build */
#define STEAM_SERVER "patch.us.wizard101.com:12700"
#define STEAM_APP "799960"
#define DEFAULT_CLIENT_ARGS "-L login.us.wizard101.com 12000"
/* What KingsIsle's launcher adds for Steam: the client then signs in with a ticket from Steam's client. */
#define STEAM_CLIENT_ARGS DEFAULT_CLIENT_ARGS " -A en-US -ST -P 0 -PT 0"
#define STATE_FILE "PatchInfo\\PlayWizard101.txt"
#define WORKERS 4
#define ATTEMPTS 6
#define TIMEOUT_MS 30000
#define DYNAMIC_WAD 5 /* the client fills these in piece by piece while you play */

typedef struct {
    char *source, *target; /* target uses backslashes and is checked to stay in the game folder */
    uint32_t size, crc, type;
    int table;
    BOOL good;
} File;

typedef struct { char *name; } Table;

static char game_dir[MAX_PATH], server[256] = DEFAULT_SERVER, client_args[2048];
static char own_name[MAX_PATH]; /* this program's place in the game's folder, when it runs from there */
static BOOL opt_full, opt_check, opt_no_launch, steam;

static File *files;
static int file_count, file_cap;
static Table *tables;
static int table_count;

/* Shared between the worker threads and the window. */
static CRITICAL_SECTION lock;
static char status_text[512], detail_text[512], error_text[512];
static volatile LONG64 bytes_done, bytes_total;
static volatile LONG next_job, stop_work, had_error;
static int *jobs, job_count;
static char url_prefix[1024];
static FILE *log_file;

enum { ST_WORKING, ST_READY, ST_FAILED, ST_PLAYING };
static volatile LONG state = ST_WORKING;
static volatile LONG client_exit;
static BOOL unchanged; /* nothing was newer on the server */

/* ---- small helpers ---- */

static void logf_(const char *format, ...)
{
    va_list args;
    if (!log_file) return;
    EnterCriticalSection(&lock);
    va_start(args, format);
    vfprintf(log_file, format, args);
    va_end(args);
    fputc('\n', log_file);
    fflush(log_file);
    LeaveCriticalSection(&lock);
}

static void set_text(char *where, const char *format, ...)
{
    va_list args;
    EnterCriticalSection(&lock);
    va_start(args, format);
    vsnprintf(where, 512, format, args);
    va_end(args);
    LeaveCriticalSection(&lock);
}

/* The first failure is the one worth showing; the rest usually follow from it. */
static BOOL fail(const char *format, ...)
{
    va_list args;
    char text[512];
    va_start(args, format);
    vsnprintf(text, sizeof text, format, args);
    va_end(args);
    if (!InterlockedExchange(&had_error, 1)) set_text(error_text, "%s", text);
    logf_("error: %s", text);
    return FALSE;
}

static void *need(void *p)
{
    if (!p) { MessageBoxA(NULL, "Out of memory.", "Wizard101", MB_OK); ExitProcess(3); }
    return p;
}

static char *copy_text(const char *s, size_t n)
{
    char *p = need(malloc(n + 1));
    memcpy(p, s, n);
    p[n] = 0;
    return p;
}

static void game_path(char *out, const char *relative) { snprintf(out, MAX_PATH, "%s\\%s", game_dir, relative); }

static BOOL make_parents(const char *path)
{
    char part[MAX_PATH];
    snprintf(part, sizeof part, "%s", path);
    for (char *p = part + 3; *p; p++) {
        if (*p != '\\') continue;
        *p = 0;
        if (!CreateDirectoryA(part, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) return FALSE;
        *p = '\\';
    }
    return TRUE;
}

/* CRC-32 with the usual polynomial, but starting from 0 and with no final inversion. */
static uint32_t crc_table[8][256];

static void crc_setup(void)
{
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t c = i;
        for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        crc_table[0][i] = c;
    }
    for (int t = 1; t < 8; t++)
        for (int i = 0; i < 256; i++) crc_table[t][i] = crc_table[0][crc_table[t - 1][i] & 255] ^ (crc_table[t - 1][i] >> 8);
}

static uint32_t crc_add(uint32_t c, const void *data, size_t n)
{
    const uint8_t *p = data;
    for (; n >= 8; n -= 8, p += 8) {
        uint32_t a, b;
        memcpy(&a, p, 4);
        memcpy(&b, p + 4, 4);
        a ^= c;
        c = crc_table[7][a & 255] ^ crc_table[6][a >> 8 & 255] ^ crc_table[5][a >> 16 & 255] ^ crc_table[4][a >> 24]
          ^ crc_table[3][b & 255] ^ crc_table[2][b >> 8 & 255] ^ crc_table[1][b >> 16 & 255] ^ crc_table[0][b >> 24];
    }
    while (n--) c = crc_table[0][(c ^ *p++) & 255] ^ (c >> 8);
    return c;
}

static char *read_file(const char *path, size_t *size)
{
    FILE *f = fopen(path, "rb");
    char *data;
    long n;
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    rewind(f);
    data = need(malloc(n + 1));
    *size = fread(data, 1, n, f);
    data[*size] = 0;
    fclose(f);
    return data;
}

/* ---- network ---- */

static SOCKET dial(const char *host, const char *port)
{
    struct addrinfo hints = {0}, *list, *a;
    SOCKET s = INVALID_SOCKET;
    DWORD timeout = TIMEOUT_MS;
    hints.ai_socktype = SOCK_STREAM; /* any family: some mobile networks are IPv6 only */
    if (getaddrinfo(host, port, &hints, &list)) return s;
    for (a = list; a; a = a->ai_next) {
        s = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (s == INVALID_SOCKET) continue;
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (char *)&timeout, sizeof timeout);
        setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (char *)&timeout, sizeof timeout);
        if (!connect(s, a->ai_addr, (int)a->ai_addrlen)) break;
        closesocket(s);
        s = INVALID_SOCKET;
    }
    freeaddrinfo(list);
    return s;
}

static BOOL send_all(SOCKET s, const void *data, int n)
{
    const char *p = data;
    while (n > 0) {
        int k = send(s, p, n, 0);
        if (k <= 0) return FALSE;
        p += k;
        n -= k;
    }
    return TRUE;
}

static BOOL recv_all(SOCKET s, void *data, int n)
{
    char *p = data;
    while (n > 0) {
        int k = recv(s, p, n, 0);
        if (k <= 0) return FALSE;
        p += k;
        n -= k;
    }
    return TRUE;
}

typedef struct {
    SOCKET s;
    char host[256], port[8];
    char buffer[65536];
    int have, at;
} Http;

typedef struct {
    int status;
    int64_t left; /* bytes of body still to read; -1: until the server closes */
    BOOL chunked, close;
} Reply;

static void http_close(Http *h)
{
    if (h->s != INVALID_SOCKET) closesocket(h->s);
    h->s = INVALID_SOCKET;
    h->have = h->at = 0;
}

static int http_fill(Http *h)
{
    h->at = 0;
    h->have = recv(h->s, h->buffer, sizeof h->buffer, 0);
    if (h->have < 0) h->have = 0;
    return h->have;
}

static BOOL http_line(Http *h, char *line, int size)
{
    int n = 0;
    for (;;) {
        char c;
        if (h->at == h->have && !http_fill(h)) return FALSE;
        c = h->buffer[h->at++];
        if (c == '\n') break;
        if (c != '\r' && n < size - 1) line[n++] = c;
    }
    line[n] = 0;
    return TRUE;
}

static BOOL split_url(const char *url, char *host, char *port, const char **path)
{
    const char *start, *slash, *colon;
    if (_strnicmp(url, "http://", 7)) return FALSE;
    start = url + 7;
    slash = strchr(start, '/');
    if (!slash) return FALSE;
    colon = memchr(start, ':', slash - start);
    if ((colon ? colon : slash) - start > 255) return FALSE;
    snprintf(host, 256, "%.*s", (int)((colon ? colon : slash) - start), start);
    snprintf(port, 8, "%.*s", colon ? (int)(slash - colon - 1) : 2, colon ? colon + 1 : "80");
    *path = slash;
    return TRUE;
}

/* Sends a GET and reads the headers. An idle connection the server has dropped is dialled once more. */
static BOOL http_get(Http *h, const char *url, int64_t from, Reply *r)
{
    char host[256], port[8], line[2048], request[4096];
    const char *path;
    if (!split_url(url, host, port, &path)) return FALSE;
    if (h->s != INVALID_SOCKET && (strcmp(host, h->host) || strcmp(port, h->port))) http_close(h);
    int n = snprintf(request, sizeof request, "GET %s HTTP/1.1\r\nHost: %s%s%s\r\nUser-Agent: KingsIsle Patcher\r\nAccept: */*\r\n",
                     path, host, strcmp(port, "80") ? ":" : "", strcmp(port, "80") ? port : "");
    if (from) n += snprintf(request + n, sizeof request - n, "Range: bytes=%lld-\r\n", (long long)from);
    n += snprintf(request + n, sizeof request - n, "\r\n");
    for (;;) {
        BOOL reused = h->s != INVALID_SOCKET;
        if (!reused) {
            strcpy(h->host, host);
            strcpy(h->port, port);
            h->s = dial(host, port);
            if (h->s == INVALID_SOCKET) return FALSE;
        }
        if (send_all(h->s, request, n) && http_line(h, line, sizeof line)) break;
        http_close(h);
        if (!reused) return FALSE;
    }
    memset(r, 0, sizeof *r);
    r->left = -1;
    if (sscanf(line, "HTTP/1.%*d %d", &r->status) != 1) { http_close(h); return FALSE; }
    while (http_line(h, line, sizeof line) && *line) {
        if (!_strnicmp(line, "Content-Length:", 15)) r->left = _strtoi64(line + 15, NULL, 10);
        else if (!_strnicmp(line, "Transfer-Encoding:", 18) && strstr(line, "chunked")) r->chunked = TRUE;
        else if (!_strnicmp(line, "Connection:", 11) && strstr(line, "close")) r->close = TRUE;
    }
    if (r->chunked) r->left = 0;
    return TRUE;
}

/* The next piece of the body: its length, 0 at the end, -1 when the connection broke. */
static int http_body(Http *h, Reply *r, char **data)
{
    int n;
    if (r->chunked && !r->left) {
        char line[128];
        if (!http_line(h, line, sizeof line)) return -1;
        if (!*line && !http_line(h, line, sizeof line)) return -1; /* the end of the chunk before */
        r->left = _strtoi64(line, NULL, 16);
        if (!r->left) {
            http_line(h, line, sizeof line);
            r->chunked = FALSE;
        }
    }
    if (!r->left) return 0;
    if (h->at == h->have && !http_fill(h)) return r->left < 0 ? 0 : -1;
    n = h->have - h->at;
    if (r->left > 0 && n > r->left) n = (int)r->left;
    *data = h->buffer + h->at;
    h->at += n;
    if (r->left > 0) r->left -= n;
    return n;
}

/* After an error or a body that was not read to its end, the connection cannot be used again. */
static void http_done(Http *h, Reply *r) { if (r->close || r->left || r->chunked) http_close(h); }

/* ---- which files make up the game ---- */

static uint16_t u16(const uint8_t *p) { return p[0] | p[1] << 8; }
static uint32_t u32(const uint8_t *p) { return u16(p) | (uint32_t)u16(p + 2) << 16; }
static void put32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = v >> 8 * i; }

static uint8_t *read_frame(SOCKET s, uint32_t *size)
{
    uint8_t head[4], *data;
    if (!recv_all(s, head, 4) || u16(head) != 0xF00D) return NULL;
    *size = u16(head + 2);
    if (*size >= 0x8000) {
        if (!recv_all(s, head, 4)) return NULL;
        *size = u32(head);
    }
    if (*size < 4 || *size > 1 << 20) return NULL;
    data = need(malloc(*size));
    if (recv_all(s, data, *size)) return data;
    free(data);
    return NULL;
}

/* A length-prefixed string inside a message; moves p past it. */
static BOOL take_text(const uint8_t **p, const uint8_t *end, char *out, int size)
{
    int n;
    if (end - *p < 2) return FALSE;
    n = u16(*p);
    *p += 2;
    if (end - *p < n || n >= size) return FALSE;
    memcpy(out, *p, n);
    out[n] = 0;
    *p += n;
    return TRUE;
}

/* The patch server says hello, we answer, ask for the latest file list and get two addresses back. */
static BOOL ask_patch_server(char *list_url, char *prefix, int size)
{
    /* control, opcode 5 (accept), then: 6 zero bytes, time, milliseconds, session id, an empty message */
    uint8_t accept[] = {0x0D, 0xF0, 27, 0, 1, 5, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0};
    /* service 8 (patch), message 2 (latest file list), with every field empty */
    uint8_t ask[4 + 4 + 4 + 30 + 1] = {0x0D, 0xF0, 39, 0, 0, 0, 0, 0, 8, 2, 34, 0};
    char host[256], ignored[1024], *colon;
    BOOL ok = FALSE;
    SOCKET s;

    strcpy(host, server);
    colon = strrchr(host, ':');
    if (!colon) return FALSE;
    *colon = 0;
    s = dial(host, colon + 1);
    if (s == INVALID_SOCKET) return FALSE;

    for (int i = 0; i < 20 && !ok; i++) {
        uint32_t n;
        uint8_t *f = read_frame(s, &n);
        if (!f) break;
        if (f[0] == 1 && f[1] == 0 && n >= 18) { /* offer: session id, 4 zero bytes, time, milliseconds */
            memcpy(accept + 14, f + 10, 8);
            memcpy(accept + 22, f + 4, 2);
            if (!send_all(s, accept, sizeof accept) || !send_all(s, ask, sizeof ask)) i = 20;
        } else if (f[0] == 0 && n >= 12 && f[4] == 8 && f[5] == 2) {
            const uint8_t *p = f + 12, *end = f + n; /* past the header and the version */
            ok = take_text(&p, end, ignored, sizeof ignored) && end - p >= 16;
            p += 16;
            ok = ok && take_text(&p, end, list_url, size) && take_text(&p, end, prefix, size);
        }
        free(f);
    }
    closesocket(s);
    return ok;
}

static char *download_to_memory(const char *url, size_t *size)
{
    for (int attempt = 0; attempt < 3 && !stop_work; attempt++) {
        Http *h = need(calloc(1, sizeof *h));
        Reply r;
        char *all = NULL, *piece;
        size_t have = 0, cap = 0;
        int n = -1;
        h->s = INVALID_SOCKET;
        if (http_get(h, url, 0, &r) && r.status == 200) {
            while ((n = http_body(h, &r, &piece)) > 0) {
                if (have + n + 1 > cap) all = need(realloc(all, cap = (have + n + 1) * 2));
                memcpy(all + have, piece, n);
                have += n;
            }
        }
        http_close(h);
        free(h);
        if (n == 0 && all) {
            all[have] = 0;
            *size = have;
            return all;
        }
        free(all);
        Sleep(1000 * (attempt + 1));
    }
    return NULL;
}

/* A path from the list, made safe: relative, inside the game folder, with backslashes. */
static char *clean_target(const char *path)
{
    char out[MAX_PATH];
    int n = 0;
    for (const char *p = path; *p;) {
        const char *end = p + strcspn(p, "/\\");
        int len = (int)(end - p);
        if (len && !(len == 1 && *p == '.')) {
            if ((len == 2 && p[0] == '.' && p[1] == '.') || n + len + 2 > MAX_PATH - 80) return NULL;
            for (int i = 0; i < len; i++) if ((uint8_t)p[i] < 32 || strchr(":*?\"<>|", p[i])) return NULL;
            if (n) out[n++] = '\\';
            memcpy(out + n, p, len);
            n += len;
        }
        p = *end ? end + 1 : end;
    }
    return n && *path != '/' && *path != '\\' ? copy_text(out, n) : NULL;
}

typedef struct { char name[64]; uint8_t type; } Field;

static BOOL parse_list(const uint8_t *data, size_t size)
{
    const uint8_t *p = data, *end = data + size;
    while (end - p >= 4) {
        Field fields[64];
        char name[128] = "";
        int n = 0, table;
        uint32_t count = u32(p);
        const uint8_t *stop;
        BOOL meta;
        p += 4;
        if (end - p < 4 || p[1] != 1 || end - p < u16(p + 2)) return FALSE;
        stop = p + u16(p + 2);
        /* The heading: field names and types, ending with the table's own name. */
        for (p += 4;;) {
            if (n == 64 || !take_text(&p, stop, fields[n].name, sizeof fields[n].name) || stop - p < 2) return FALSE;
            fields[n].type = *p;
            p += 2;
            if (!strcmp(fields[n].name, "_TargetTable")) {
                if (!take_text(&p, stop, name, sizeof name)) return FALSE;
                break;
            }
            n++;
        }
        p = stop;
        meta = !strcmp(name, "_TableList") || !strcmp(name, "About") || !strcmp(name, "PatchClient");
        if (!meta && (!*name || strpbrk(name, ":/\\*?\"<>|") || strstr(name, ".."))) return FALSE;
        table = table_count;
        if (!meta) {
            tables = need(realloc(tables, (table_count + 1) * sizeof *tables));
            tables[table_count++].name = copy_text(name, strlen(name));
        }
        while (count--) {
            const uint8_t *v = p + 4, *next;
            char source[512] = "", target[512] = "";
            File f = {0};
            if (end - p < 4 || p[1] != 2 || u16(p + 2) < 4 || end - p < u16(p + 2)) return FALSE;
            next = p + u16(p + 2);
            for (int i = 0; i < n; i++) {
                static const uint8_t widths[] = {0, 8, 4, 4, 4, 1, 1, 2, 8};
                if (fields[i].type == 9 || fields[i].type == 10) {
                    char *out = !strcmp(fields[i].name, "SrcFileName") ? source : !strcmp(fields[i].name, "TarFileName") ? target : NULL;
                    char other[4096];
                    if (!take_text(&v, next, out ? out : other, out ? 512 : sizeof other)) return FALSE;
                } else {
                    int w = fields[i].type < sizeof widths ? widths[fields[i].type] : 0;
                    if (!w || next - v < w) return FALSE;
                    if (w == 4) {
                        if (!strcmp(fields[i].name, "Size")) f.size = u32(v);
                        else if (!strcmp(fields[i].name, "CRC")) f.crc = u32(v);
                        else if (!strcmp(fields[i].name, "FileType")) f.type = u32(v);
                    }
                    v += w;
                }
            }
            p = next;
            if (meta || !*source) continue;
            f.target = clean_target(*target ? target : source);
            if (!f.target) return FALSE;
            f.source = copy_text(source, strlen(source));
            f.table = table;
            if (file_count == file_cap) files = need(realloc(files, (file_cap = file_cap * 2 + 1024) * sizeof *files));
            files[file_count++] = f;
        }
    }
    return p == end && file_count > 0;
}

/* ---- checking and downloading ---- */

/* PatchInfo\CRC_<table>.dat, in KingsIsle's own format: name CRC, size, CRC, 0, time. */
static void load_known(BOOL *wanted)
{
    for (int t = 0; t < table_count; t++) {
        char name[256], path[MAX_PATH];
        size_t size;
        uint8_t *data;
        if (!wanted[t]) continue;
        snprintf(name, sizeof name, "PatchInfo\\CRC_%s.dat", tables[t].name);
        game_path(path, name);
        data = (uint8_t *)read_file(path, &size);
        if (!data) continue;
        for (int i = 0; i < file_count; i++) {
            uint32_t key;
            if (files[i].table != t) continue;
            key = crc_add(0, files[i].source, strlen(files[i].source));
            for (size_t at = 0; at + 24 <= size; at += 24)
                if (u32(data + at) == key) {
                    WIN32_FILE_ATTRIBUTE_DATA info;
                    game_path(path, files[i].target);
                    files[i].good = u32(data + at + 4) == files[i].size && u32(data + at + 8) == files[i].crc
                        && GetFileAttributesExA(path, GetFileExInfoStandard, &info)
                        && !info.nFileSizeHigh && info.nFileSizeLow == files[i].size;
                    break;
                }
        }
        free(data);
    }
}

static void save_known(BOOL *wanted)
{
    FILETIME now;
    ULARGE_INTEGER ms;
    GetSystemTimeAsFileTime(&now);
    ms.LowPart = now.dwLowDateTime;
    ms.HighPart = now.dwHighDateTime;
    ms.QuadPart = ms.QuadPart / 10000 - 11644473600000ULL;
    for (int t = 0; t < table_count; t++) {
        char name[256], path[MAX_PATH];
        FILE *f;
        if (!wanted[t]) continue;
        snprintf(name, sizeof name, "PatchInfo\\CRC_%s.dat", tables[t].name);
        game_path(path, name);
        f = fopen(path, "wb");
        if (!f) continue;
        for (int i = 0; i < file_count; i++) {
            uint8_t r[24] = {0};
            if (files[i].table != t || !files[i].good) continue;
            put32(r, crc_add(0, files[i].source, strlen(files[i].source)));
            put32(r + 4, files[i].size);
            put32(r + 8, files[i].crc);
            memcpy(r + 16, &ms.QuadPart, 8);
            fwrite(r, 1, sizeof r, f);
        }
        fclose(f);
    }
}

static BOOL file_matches(const File *f)
{
    static char buffer[1 << 20];
    char path[MAX_PATH];
    LARGE_INTEGER size;
    uint32_t crc = 0;
    DWORD n;
    HANDLE h;
    game_path(path, f->target);
    h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (h == INVALID_HANDLE_VALUE) return FALSE;
    if (!GetFileSizeEx(h, &size) || size.QuadPart != f->size) { CloseHandle(h); return FALSE; }
    while (!stop_work && ReadFile(h, buffer, sizeof buffer, &n, NULL) && n) crc = crc_add(crc, buffer, n);
    CloseHandle(h);
    return !stop_work && crc == f->crc;
}

static void file_url(char *out, int size, const char *source)
{
    int n = snprintf(out, size, "%s%s", url_prefix, url_prefix[strlen(url_prefix) - 1] == '/' ? "" : "/");
    for (const uint8_t *p = (const uint8_t *)source; *p && n < size - 4; p++) {
        uint8_t c = *p == '\\' ? '/' : *p;
        if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || strchr("/-_.~()!$&'+,;=@", c)) out[n++] = c;
        else n += snprintf(out + n, size - n, "%%%02X", c);
    }
    out[n] = 0;
}

/* Into <file>.part, renamed only once its checksum is right. A cut download carries on where it stopped. */
static BOOL download(Http *h, const File *f)
{
    char url[2048], path[MAX_PATH], part[MAX_PATH + 8];
    const char *why = "the connection was cut";
    uint32_t crc = 0, have = 0;
    HANDLE out;
    BOOL ok = FALSE;

    file_url(url, sizeof url, f->source);
    game_path(path, f->target);
    snprintf(part, sizeof part, "%s.part", path);
    if (!make_parents(path)) return fail("Could not create the folder for %s.", f->target);
    out = CreateFileA(part, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (out == INVALID_HANDLE_VALUE) return fail("Could not write %s (error %lu).", f->target, GetLastError());

    for (int attempt = 0; attempt < ATTEMPTS && !stop_work; attempt++) {
        Reply r;
        char *data;
        int n = -1;
        if (attempt) {
            logf_("retry %d: %s from byte %u (%s)", attempt, f->target, have, why);
            for (int i = 0; i < attempt * 10 && !stop_work; i++) Sleep(100);
        }
        if (!http_get(h, url, have, &r)) { why = "could not connect"; continue; }
        if (r.status != 200 && r.status != 206) {
            why = r.status == 404 ? "the server does not have it" : "the server refused";
            http_close(h);
            continue;
        }
        if (r.status == 200 && have) { /* no resuming here: start over */
            InterlockedExchangeAdd64(&bytes_done, -(LONG64)have);
            SetFilePointer(out, 0, NULL, FILE_BEGIN);
            SetEndOfFile(out);
            crc = have = 0;
        }
        while (!stop_work && have < f->size && (n = http_body(h, &r, &data)) > 0) {
            DWORD written;
            if ((uint32_t)n > f->size - have) n = f->size - have;
            if (!WriteFile(out, data, n, &written, NULL) || written != (DWORD)n) {
                CloseHandle(out);
                DeleteFileA(part);
                http_close(h);
                return fail("Could not save %s. The iPhone may be out of space.", f->target);
            }
            crc = crc_add(crc, data, n);
            have += n;
            InterlockedExchangeAdd64(&bytes_done, n);
        }
        if (stop_work) break;
        http_done(h, &r);
        if (have < f->size) { why = "the connection was cut"; http_close(h); continue; }
        if (crc == f->crc) { ok = TRUE; break; }
        why = "its checksum was wrong";
        http_close(h);
        InterlockedExchangeAdd64(&bytes_done, -(LONG64)have);
        SetFilePointer(out, 0, NULL, FILE_BEGIN);
        SetEndOfFile(out);
        crc = have = 0;
    }
    CloseHandle(out);
    if (ok && !MoveFileExA(part, path, MOVEFILE_REPLACE_EXISTING)) {
        ok = fail("Could not replace %s (error %lu).", f->target, GetLastError());
    } else if (!ok && !stop_work) {
        fail("Could not download %s: %s.", f->target, why);
    }
    if (!ok) DeleteFileA(part);
    return ok;
}

static DWORD WINAPI download_thread(void *unused)
{
    Http *h = need(calloc(1, sizeof *h));
    (void)unused;
    h->s = INVALID_SOCKET;
    while (!stop_work) {
        LONG i = InterlockedIncrement(&next_job) - 1;
        if (i >= job_count) break;
        if (download(h, &files[jobs[i]])) files[jobs[i]].good = TRUE;
        else stop_work = 1;
    }
    http_close(h);
    free(h);
    return 0;
}

static BOOL has_line(const char *text, const char *line)
{
    size_t n = strlen(line);
    for (const char *p = text; p && *p;) {
        size_t len = strcspn(p, "\r\n");
        if (len == n && !memcmp(p, line, n)) return TRUE;
        p += len;
        p += strspn(p, "\r\n");
    }
    return FALSE;
}

static int by_size_down(const void *a, const void *b)
{
    uint32_t x = files[*(const int *)a].size, y = files[*(const int *)b].size;
    return x < y ? 1 : x > y ? -1 : 0;
}

static BOOL client_exists(void)
{
    char path[MAX_PATH];
    game_path(path, "Bin\\WizardGraphicalClient.exe");
    return GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES;
}

static BOOL client_is_32bit(void)
{
    char path[MAX_PATH];
    DWORD type;
    game_path(path, "Bin\\WizardGraphicalClient.exe");
    return GetBinaryTypeA(path, &type) && type == SCS_32BIT_BINARY;
}

/* Steam delivers zones without listing them in LocalPackagesList.txt, so one with a file here counts as installed. */
static void want_zones_on_disk(BOOL *wanted)
{
    char path[MAX_PATH];
    for (int i = 0; i < file_count; i++) {
        if (wanted[files[i].table]) continue;
        game_path(path, files[i].target);
        if (GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES) wanted[files[i].table] = TRUE;
    }
}

static void forget_list(void)
{
    for (int i = 0; i < file_count; i++) { free(files[i].source); free(files[i].target); }
    for (int i = 0; i < table_count; i++) free(tables[i].name);
    file_count = table_count = job_count = 0;
    bytes_done = bytes_total = 0;
    next_job = stop_work = had_error = 0;
}

static BOOL update_files(const char *list_url)
{
    char path[MAX_PATH], *packages, *list;
    size_t size;
    BOOL *wanted, ok = FALSE;
    ULARGE_INTEGER room;
    HANDLE threads[WORKERS];
    int todo = 0, checked = 0, broken = 0;
    FILE *f;

    set_text(status_text, "Getting the list of game files...");
    list = download_to_memory(list_url, &size);
    if (!list) return fail("Could not download the list of game files.");
    if (!parse_list((uint8_t *)list, size)) {
        free(list);
        return fail("The list of game files has changed its format. PlayWizard101 needs an update.");
    }
    game_path(path, "PatchInfo\\LatestFileList.bin");
    if (!make_parents(path)) { free(list); return fail("Could not create the game folder."); }
    f = fopen(path, "wb");
    if (f) { fwrite(list, 1, size, f); fclose(f); }
    free(list);

    /* The base game, plus every zone the client has fetched since, or simply everything. */
    game_path(path, "LocalPackagesList.txt");
    packages = read_file(path, &size);
    wanted = need(calloc(table_count, sizeof *wanted));
    for (int t = 0; t < table_count; t++)
        wanted[t] = opt_full || !strcmp(tables[t].name, "Base") || has_line(packages, tables[t].name);
    if (steam) want_zones_on_disk(wanted);

    if (!opt_check) load_known(wanted);
    for (int i = 0; i < file_count; i++) {
        if (files[i].type == DYNAMIC_WAD && !opt_full) files[i].table = -1;
        else if (*own_name && !lstrcmpiA(files[i].target, own_name)) files[i].table = -1; /* we run under this name */
        else if (wanted[files[i].table]) todo++;
        else files[i].table = -1;
    }
    jobs = need(realloc(jobs, (todo + 1) * sizeof *jobs));
    set_text(status_text, "Checking game files...");
    if (steam) set_text(detail_text, "The first check reads the whole game, which can take several minutes.");
    for (int i = 0; i < file_count && !stop_work; i++) {
        if (files[i].table < 0) continue;
        if (!files[i].good) files[i].good = file_matches(&files[i]);
        if (!files[i].good) {
            jobs[job_count++] = i;
            bytes_total += files[i].size;
        }
        if (++checked % 20 == 0) set_text(detail_text, "%d of %d", checked, todo);
    }
    logf_("%d tables, %d files checked, %d to download, %lld bytes", table_count, todo, job_count, (long long)bytes_total);

    if (!stop_work && job_count) {
        /* Files are replaced one at a time, so the room needed is what the downloads add. */
        if (GetDiskFreeSpaceExA(game_dir, &room, NULL, NULL) && room.QuadPart < (ULONGLONG)bytes_total) {
            fail("Not enough space: %.1f GB to download, %.1f GB free.", bytes_total / 1e9, room.QuadPart / 1e9);
        } else {
            qsort(jobs, job_count, sizeof *jobs, by_size_down);
            set_text(status_text, client_exists() ? "Updating Wizard101" : "Installing Wizard101");
            for (int i = 0; i < WORKERS; i++) threads[i] = CreateThread(NULL, 0, download_thread, NULL, 0, NULL);
            WaitForMultipleObjects(WORKERS, threads, TRUE, INFINITE);
            for (int i = 0; i < WORKERS; i++) CloseHandle(threads[i]);
        }
    }
    save_known(wanted); /* also after a failure, so that the next run does not check it all again */

    for (int i = 0; i < file_count; i++) if (files[i].table >= 0 && !files[i].good) broken++;
    ok = !stop_work && !had_error && !broken;
    if (ok && opt_full) {
        f = fopen(path, "ab");
        if (f) {
            if (size && packages && packages[size - 1] != '\n') fputc('\n', f);
            for (int t = 0; t < table_count; t++)
                if (strcmp(tables[t].name, "Base") && !has_line(packages, tables[t].name)) fprintf(f, "%s\n", tables[t].name);
            fclose(f);
        }
    }
    free(packages);
    free(wanted);
    return ok;
}

/* TRUE when the game is ready to start. */
static BOOL update(void)
{
    char path[MAX_PATH], list_url[1024] = "", *old, now[1100];
    size_t size;
    BOOL ok;

    forget_list();
    set_text(error_text, "");
    set_text(detail_text, "");
    set_text(status_text, "Checking for updates...");
    if (!ask_patch_server(list_url, url_prefix, sizeof url_prefix) || !*url_prefix) {
        logf_("patch server %s did not answer", server);
        if (client_exists() && !opt_full && !opt_check) {
            set_text(detail_text, "KingsIsle's update server did not answer, so updates were skipped.");
            return TRUE;
        }
        return fail("KingsIsle's update server did not answer. Check the connection.");
    }
    logf_("file list %s, files from %s", list_url, url_prefix);

    game_path(path, STATE_FILE);
    old = read_file(path, &size);
    if (old && strstr(old, "everything")) opt_full = TRUE; /* chosen once, kept for later updates */
    snprintf(now, sizeof now, "%s\n%s\n", list_url, opt_full ? "everything" : "base");
    ok = old && !strcmp(old, now) && !opt_check && client_exists();
    free(old);
    unchanged = ok;
    if (ok) return TRUE;

    if (!update_files(list_url)) return FALSE;
    if (!client_exists()) return fail("The download finished without the game's program in it.");
    FILE *f = fopen(path, "wb");
    if (f) { fputs(now, f); fclose(f); }
    opt_check = FALSE;
    return TRUE;
}

static DWORD WINAPI work_thread(void *unused)
{
    BOOL ok = update();
    (void)unused;
    if (ok) {
        set_text(status_text, "Wizard101 is ready.");
        if (client_is_32bit()) set_text(detail_text, "This is the 32-bit client. It may not start on an iPhone 17.");
        logf_("ready%s", client_is_32bit() ? " (32-bit client)" : "");
    }
    state = ok ? ST_READY : ST_FAILED;
    return 0;
}

/* Runs the game until it is over. The window is gone by then: Madeira draws small windows over the game's
 * picture, so ours would cover the login page. FALSE if the game did not start, and the window comes back. */
static BOOL run_client(void)
{
    char exe[MAX_PATH], bin[MAX_PATH], line[MAX_PATH + 2100];
    STARTUPINFOA si = {.cb = sizeof si};
    PROCESS_INFORMATION pi;
    DWORD code = 0, began = GetTickCount();
    game_path(exe, "Bin\\WizardGraphicalClient.exe");
    game_path(bin, "Bin");
    snprintf(line, sizeof line, "\"%s\" %s", exe, client_args);
    if (steam) { /* as Steam sets them for what it starts; the client needs them to find Steam */
        SetEnvironmentVariableA("SteamAppId", STEAM_APP);
        SetEnvironmentVariableA("SteamGameId", STEAM_APP);
    }
    logf_("starting the client: %s", client_args);
    if (!CreateProcessA(exe, line, NULL, NULL, FALSE, 0, NULL, bin, &si, &pi))
        return fail("Wizard101 could not be started (error %lu).", GetLastError());
    /* Madeira ends the session with its first program, so this one stays until the game is over. */
    WaitForSingleObject(pi.hProcess, INFINITE);
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    logf_("the client ended with code 0x%lX after %lu s", code, (GetTickCount() - began) / 1000);
    if (code && GetTickCount() - began < 20000)
        return fail("Wizard101 closed right after it started (code 0x%lX). Try Check files.", code);
    client_exit = code;
    return TRUE;
}

/* ---- window ---- */

enum { ID_PLAY = 1, ID_FULL, ID_CHECK, ID_QUIT, TIMER = 1 };
#define WIDTH 660
#define HEIGHT 230
static HWND buttons[5];
static HFONT big, small_;
static DWORD ready_at;
static BOOL hold; /* a button was pressed, so do not start by itself */

static void start_work(void)
{
    state = ST_WORKING;
    ready_at = 0;
    CloseHandle(CreateThread(NULL, 0, work_thread, NULL, 0, NULL));
}

/* Closes the window, which ends its message loop; WinMain then starts the game. */
static void play(HWND w)
{
    state = ST_PLAYING;
    DestroyWindow(w);
}

static void paint(HWND w)
{
    PAINTSTRUCT ps;
    RECT r;
    char status[512], detail[600];
    double done = (double)bytes_done, total = (double)bytes_total;
    HDC screen = BeginPaint(w, &ps), dc;
    HBITMAP bitmap;
    HBRUSH back = CreateSolidBrush(RGB(32, 24, 54)), bar = CreateSolidBrush(RGB(70, 56, 104)), fill = CreateSolidBrush(RGB(245, 195, 44));

    GetClientRect(w, &r);
    dc = CreateCompatibleDC(screen);
    bitmap = CreateCompatibleBitmap(screen, r.right, r.bottom);
    SelectObject(dc, bitmap);
    FillRect(dc, &r, back);
    EnterCriticalSection(&lock);
    snprintf(status, sizeof status, "%s", state == ST_FAILED ? "Something went wrong" : status_text);
    snprintf(detail, sizeof detail, "%s", state == ST_FAILED ? error_text : detail_text);
    LeaveCriticalSection(&lock);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(255, 255, 255));
    SelectObject(dc, big);
    RECT line = {24, 14, r.right - 24, 52};
    DrawTextA(dc, status, -1, &line, DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    if (state == ST_WORKING && total > 0) {
        RECT b = {24, 62, r.right - 24, 80};
        FillRect(dc, &b, bar);
        b.right = b.left + (LONG)((b.right - b.left) * (done < total ? done / total : 1));
        FillRect(dc, &b, fill);
        snprintf(detail, sizeof detail, "%.2f of %.2f GB. Keep Madeira open; if it stops, it carries on next time.", done / 1e9, total / 1e9);
    }
    SelectObject(dc, small_);
    SetTextColor(dc, RGB(215, 206, 235));
    RECT text = {24, 88, r.right - 24, 146};
    DrawTextA(dc, detail, -1, &text, DT_WORDBREAK | DT_NOPREFIX);
    BitBlt(screen, 0, 0, r.right, r.bottom, dc, 0, 0, SRCCOPY);
    DeleteDC(dc);
    DeleteObject(bitmap);
    DeleteObject(back);
    DeleteObject(bar);
    DeleteObject(fill);
    EndPaint(w, &ps);
}

static LRESULT CALLBACK window_proc(HWND w, UINT m, WPARAM wp, LPARAM lp)
{
    static LONG shown = -1;
    switch (m) {
    case WM_TIMER:
        if (shown != state) {
            shown = state;
            SetWindowTextA(buttons[ID_PLAY], state == ST_FAILED ? "Try again" : "Play");
            EnableWindow(buttons[ID_PLAY], state == ST_READY || state == ST_FAILED);
            EnableWindow(buttons[ID_FULL], (state == ST_READY || state == ST_FAILED) && !opt_full);
            EnableWindow(buttons[ID_CHECK], state == ST_READY || state == ST_FAILED);
            if (state == ST_READY) ready_at = GetTickCount();
        }
        if (opt_no_launch && (state == ST_READY || state == ST_FAILED)) {
            client_exit = state == ST_READY ? 0 : 1;
            DestroyWindow(w);
            return 0;
        }
        /* A moment to press another button, then the game starts by itself. */
        if (state == ST_READY && !hold && GetTickCount() - ready_at > (unchanged ? 1200 : 3000)) {
            play(w);
            return 0;
        }
        InvalidateRect(w, NULL, FALSE);
        return 0;
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case ID_PLAY:
            if (state == ST_READY) play(w);
            else if (state == ST_FAILED) { hold = FALSE; start_work(); }
            break;
        case ID_FULL:
            if (state != ST_READY && state != ST_FAILED) break;
            hold = opt_full = TRUE;
            start_work();
            break;
        case ID_CHECK:
            if (state != ST_READY && state != ST_FAILED) break;
            hold = opt_check = TRUE;
            start_work();
            break;
        case ID_QUIT: SendMessageA(w, WM_CLOSE, 0, 0); break;
        }
        return 0;
    case WM_CLOSE:
        DestroyWindow(w);
        return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: paint(w); return 0;
    }
    return DefWindowProcA(w, m, wp, lp);
}

static void read_arguments(void)
{
    char own[MAX_PATH], root[MAX_PATH], path[MAX_PATH + 40], app[32] = "", *slash;
    BOOL has_server = FALSE, has_login = FALSE;
    GetModuleFileNameA(NULL, own, sizeof own);
    slash = strrchr(own, '\\');
    /* Steam's copy: KingsIsle's launcher, whose name we have, is in the game's folder or somewhere below it. */
    snprintf(root, sizeof root, "%s", own);
    for (int up = 0; up < 5 && !steam && (slash = strrchr(root, '\\')); up++) {
        *slash = 0;
        snprintf(path, sizeof path, "%s\\Bin\\WizardGraphicalClient.exe", root);
        if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES) continue;
        snprintf(path, sizeof path, "%s\\Bin\\steam_api64.dll", root);
        GetEnvironmentVariableA("SteamAppId", app, sizeof app);
        steam = !strcmp(app, STEAM_APP) || GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES;
        if (!steam) break;
        snprintf(game_dir, sizeof game_dir, "%s", root);
        snprintf(own_name, sizeof own_name, "%s", own + strlen(root) + 1);
    }
    slash = strrchr(own, '\\');
    if (slash) *slash = 0;
    if (!steam) snprintf(game_dir, sizeof game_dir, "%s%sWizard101", own, slash && slash[-1] == ':' ? "\\" : own[strlen(own) - 1] == '\\' ? "" : "\\");
    for (int i = 1; i < __argc; i++) {
        const char *a = __argv[i];
        if (!strcmp(a, "--dir") && i + 1 < __argc) snprintf(game_dir, sizeof game_dir, "%s", __argv[++i]);
        else if (!strcmp(a, "--patch-server") && i + 1 < __argc) {
            snprintf(server, sizeof server, "%s", __argv[++i]);
            has_server = TRUE;
        }
        else if (!strcmp(a, "--full")) opt_full = TRUE;
        else if (!strcmp(a, "--check")) opt_check = TRUE;
        else if (!strcmp(a, "--no-launch")) opt_no_launch = TRUE;
        else {
            size_t n = strlen(client_args);
            if (!strcmp(a, "-L")) has_login = TRUE;
            snprintf(client_args + n, sizeof client_args - n, strchr(a, ' ') ? "%s\"%s\"" : "%s%s", n ? " " : "", a);
        }
    }
    /* Steam may pass arguments meant for KingsIsle's launcher; only a login server makes them the client's. */
    if (steam && !has_login) strcpy(client_args, STEAM_CLIENT_ARGS);
    if (!*client_args) strcpy(client_args, DEFAULT_CLIENT_ARGS);
    if (steam && !has_server) strcpy(server, STEAM_SERVER);
}

static void show_window(HINSTANCE instance)
{
    static const struct { const char *text; int id, x, width; } items[] = {
        {"Play", ID_PLAY, 24, 130}, {"Get every zone now", ID_FULL, 166, 196}, {"Check files", ID_CHECK, 374, 136}, {"Quit", ID_QUIT, 522, 114},
    };
    RECT r = {0, 0, WIDTH, HEIGHT};
    DWORD style = WS_POPUP | WS_CAPTION | WS_CLIPCHILDREN;
    HWND w;
    MSG m;
    AdjustWindowRect(&r, style, FALSE);
    w = CreateWindowA("PlayWizard101", "Wizard101", style, (GetSystemMetrics(SM_CXSCREEN) - (r.right - r.left)) / 2,
                      (GetSystemMetrics(SM_CYSCREEN) - (r.bottom - r.top)) / 3, r.right - r.left, r.bottom - r.top, NULL, NULL, instance, NULL);
    for (int i = 0; i < 4; i++) {
        buttons[items[i].id] = CreateWindowA("BUTTON", items[i].text, WS_CHILD | WS_VISIBLE | WS_TABSTOP, items[i].x, 160, items[i].width, 50,
                                             w, (HMENU)(INT_PTR)items[i].id, instance, NULL);
        SendMessageA(buttons[items[i].id], WM_SETFONT, (WPARAM)small_, TRUE);
    }
    ShowWindow(w, SW_SHOW);
    SetForegroundWindow(w);
    SetTimer(w, TIMER, 200, NULL);
    while (GetMessageA(&m, NULL, 0, 0) > 0) {
        if (IsDialogMessageA(w, &m)) continue;
        TranslateMessage(&m);
        DispatchMessageA(&m);
    }
}

int WINAPI WinMain(HINSTANCE instance, HINSTANCE previous, LPSTR command, int show)
{
    WNDCLASSA c = {0};
    WSADATA wsa;
    char path[MAX_PATH + 32];
    (void)previous; (void)command; (void)show;

    InitializeCriticalSection(&lock);
    crc_setup();
    read_arguments();
    WSAStartup(MAKEWORD(2, 2), &wsa);
    snprintf(path, sizeof path, "%s-launcher.log", game_dir);
    make_parents(path);
    log_file = fopen(path, "w");
    logf_("PlayWizard101 1.3%s, game folder %s, patch server %s", steam ? " started for Steam" : "", game_dir, server);

    c.lpfnWndProc = window_proc;
    c.hInstance = instance;
    c.hCursor = LoadCursorA(NULL, (LPCSTR)IDC_ARROW);
    c.lpszClassName = "PlayWizard101";
    RegisterClassA(&c);
    big = CreateFontA(-28, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, "Arial");
    small_ = CreateFontA(-19, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, "Arial");
    start_work();
    for (;;) {
        show_window(instance);
        if (state != ST_PLAYING || run_client()) break;
        state = ST_FAILED;
    }
    stop_work = 1;
    logf_("closed");
    ExitProcess(client_exit);
}
