/* HTTP on the loopback address, JSON helpers and the platform bits (Windows, Linux, macOS). */
#ifdef _WIN32
#define _CRT_RAND_S
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <shellapi.h>
#include <winioctl.h>
#include <direct.h>
typedef SOCKET sock_t;
#define CLOSESOCK closesocket
#else
#include <sys/socket.h>
#include <sys/select.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <signal.h>
#include <spawn.h>
#if defined(__GLIBC__) || defined(__APPLE__)
#include <execinfo.h>
#endif
#include <fcntl.h>
#include <dirent.h>
#include <pwd.h>
#include <time.h>
typedef int sock_t;
#define CLOSESOCK close
#define INVALID_SOCKET (-1)
extern char **environ;
#endif
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <errno.h>
#include <sys/stat.h>
#include "desktop.h"

/* ================================================================ buffer */

void buf_add(buf *b, const void *s, size_t n) {
    if (b->n + n + 1 > b->cap) {
        size_t c = b->cap ? b->cap : 256;
        while (c < b->n + n + 1) c *= 2;
        char *p = realloc(b->p, c);
        if (!p) return;
        b->p = p; b->cap = c;
    }
    memcpy(b->p + b->n, s, n); b->n += n; b->p[b->n] = 0;
}
void buf_str(buf *b, const char *s) { buf_add(b, s, strlen(s)); }
void buf_fmt(buf *b, const char *fmt, ...) {
    char tmp[1024]; va_list ap;
    va_start(ap, fmt); int k = vsnprintf(tmp, sizeof tmp, fmt, ap); va_end(ap);
    if (k < 0) return;
    if ((size_t)k < sizeof tmp) { buf_add(b, tmp, (size_t)k); return; }
    char *big = malloc((size_t)k + 1);
    if (!big) return;
    va_start(ap, fmt); vsnprintf(big, (size_t)k + 1, fmt, ap); va_end(ap);
    buf_add(b, big, (size_t)k); free(big);
}
void buf_free(buf *b) { free(b->p); b->p = NULL; b->n = b->cap = 0; }

void js_str(buf *b, const char *s) {
    buf_add(b, "\"", 1);
    for (const unsigned char *p = (const unsigned char *)(s ? s : ""); *p; p++) {
        switch (*p) {
        case '"': buf_str(b, "\\\""); break;
        case '\\': buf_str(b, "\\\\"); break;
        case '\n': buf_str(b, "\\n"); break;
        case '\r': buf_str(b, "\\r"); break;
        case '\t': buf_str(b, "\\t"); break;
        default:
            if (*p < 0x20) buf_fmt(b, "\\u%04x", *p);
            else buf_add(b, p, 1);
        }
    }
    buf_add(b, "\"", 1);
}
void js_comma(buf *b) { if (b->n && b->p[b->n - 1] != '{' && b->p[b->n - 1] != '[') buf_add(b, ",", 1); }
void js_key(buf *b, const char *k) { js_comma(b); js_str(b, k); buf_add(b, ":", 1); }
void js_kstr(buf *b, const char *k, const char *v) { js_key(b, k); js_str(b, v); }
void js_kint(buf *b, const char *k, long long v) { js_key(b, k); buf_fmt(b, "%lld", v); }
void js_knum(buf *b, const char *k, double v) { js_key(b, k); if (v != v) buf_str(b, "null"); else buf_fmt(b, "%.6g", v); }
void js_kbool(buf *b, const char *k, int v) { js_key(b, k); buf_str(b, v ? "true" : "false"); }
void js_open(buf *b, char c) { buf_add(b, &c, 1); }
void js_close(buf *b, char c) { buf_add(b, &c, 1); }

void resp_json(response *s, buf *b) { s->status = 200; s->type = "application/json"; buf_free(&s->body); s->body = *b; memset(b, 0, sizeof *b); }
void resp_error(response *s, int status, const char *msg) {
    buf b = {0}; js_open(&b, '{'); js_kstr(&b, "error", msg); js_close(&b, '}');
    resp_json(s, &b); s->status = status;
}

/* =============================================================== request */

typedef struct { char *k, *v; } kv;
typedef struct { request r; kv *p; int np, cap; char *hdr; } req_full;

static int hexv(int c) { return isdigit(c) ? c - '0' : (c >= 'a' && c <= 'f') ? c - 'a' + 10 : (c >= 'A' && c <= 'F') ? c - 'A' + 10 : -1; }
static char *url_decode(const char *s, size_t n) {
    char *o = malloc(n + 1), *d = o;
    if (!o) return NULL;
    for (size_t i = 0; i < n; i++) {
        if (s[i] == '+') *d++ = ' ';
        else if (s[i] == '%' && i + 2 < n && hexv(s[i + 1]) >= 0 && hexv(s[i + 2]) >= 0) { *d++ = (char)(hexv(s[i + 1]) * 16 + hexv(s[i + 2])); i += 2; }
        else *d++ = s[i];
    }
    *d = 0;
    return o;
}
static void parse_pairs(req_full *f, const char *s, size_t n) {
    size_t i = 0;
    while (i < n) {
        size_t j = i; while (j < n && s[j] != '&') j++;
        size_t e = i; while (e < j && s[e] != '=') e++;
        if (e > i) {
            if (f->np == f->cap) { int c = f->cap ? f->cap * 2 : 16; kv *p = realloc(f->p, sizeof *p * (size_t)c); if (!p) return; f->p = p; f->cap = c; }
            f->p[f->np].k = url_decode(s + i, e - i);
            f->p[f->np].v = url_decode(s + (e < j ? e + 1 : j), e < j ? j - e - 1 : 0);
            f->np++;
        }
        i = j + 1;
    }
}
const char *req_param(request *r, const char *name) {
    req_full *f = (req_full *)r;
    for (int i = 0; i < f->np; i++) if (!strcmp(f->p[i].k, name)) return f->p[i].v;
    return NULL;
}
int req_params(request *r, const char *name, const char **out, int max) {
    req_full *f = (req_full *)r; int n = 0;
    for (int i = 0; i < f->np && n < max; i++) if (!strcmp(f->p[i].k, name)) out[n++] = f->p[i].v;
    return n;
}
int req_int(request *r, const char *name, int def) { const char *v = req_param(r, name); return v && *v ? atoi(v) : def; }
double req_num(request *r, const char *name, double def) { const char *v = req_param(r, name); return v && *v ? atof(v) : def; }

/* ================================================================ server */

static sock_t g_listen = INVALID_SOCKET;

int server_start(int *port) { return server_start_at(port, 0); }

int server_start_at(int *port, int prefer) {
#ifdef _WIN32
    WSADATA w; if (WSAStartup(MAKEWORD(2, 2), &w)) return -1;
#else
    signal(SIGPIPE, SIG_IGN);
    signal(SIGCHLD, SIG_IGN);       /* browsers we start are reaped automatically */
#endif
    int tries[3] = { prefer > 0 ? prefer : 47823, 47823, 0 };    /* a fixed port first, so the window keeps its size and zoom */
    for (int t = 0; t < 3; t++) {
        if (t == 1 && tries[0] == 47823) continue;
        sock_t s = socket(AF_INET, SOCK_STREAM, 0);
        if (s == INVALID_SOCKET) return -1;
#ifndef _WIN32
        int one = 1; setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);   /* relaunch right away */
#endif
        struct sockaddr_in a; memset(&a, 0, sizeof a);
        a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_LOOPBACK); a.sin_port = htons((unsigned short)tries[t]);
#ifndef _WIN32
        fcntl(s, F_SETFD, FD_CLOEXEC);     /* programs we start (browser, update helper) mustn't keep the port */
#endif
        if (bind(s, (struct sockaddr *)&a, sizeof a) == 0 && listen(s, 16) == 0) {
            socklen_t l = sizeof a;
            getsockname(s, (struct sockaddr *)&a, &l);
            *port = ntohs(a.sin_port);
            g_listen = s;
            return 0;
        }
        CLOSESOCK(s);
    }
    return -1;
}

static int send_all(sock_t s, const char *p, size_t n) {
    while (n > 0) {
        int k = (int)send(s, p, (int)(n > 1 << 20 ? 1 << 20 : n), 0);
        if (k <= 0) return -1;
        p += k; n -= (size_t)k;
    }
    return 0;
}

static const char *status_text(int s) {
    switch (s) { case 200: return "OK"; case 400: return "Bad Request"; case 403: return "Forbidden"; case 404: return "Not Found";
                 case 409: return "Conflict"; case 413: return "Too Large"; default: return "Error"; }
}

static void handle_conn(sock_t c, void (*handler)(request *, response *)) {
    req_full f; memset(&f, 0, sizeof f);
    size_t cap = 65536, n = 0; char *h = malloc(cap + 1);
    if (!h) { CLOSESOCK(c); return; }
    char *end = NULL;
    while (n < cap) {
        int k = (int)recv(c, h + n, (int)(cap - n), 0);
        if (k <= 0) break;
        n += (size_t)k; h[n] = 0;
        if ((end = strstr(h, "\r\n\r\n"))) break;
    }
    response resp; memset(&resp, 0, sizeof resp);
    if (!end) { free(h); CLOSESOCK(c); return; }
    *end = 0;
    size_t hdr_len = (size_t)(end - h) + 4;
    /* request line */
    char *sp1 = strchr(h, ' '), *sp2 = sp1 ? strchr(sp1 + 1, ' ') : NULL;
    if (!sp1 || !sp2) { free(h); CLOSESOCK(c); return; }
    snprintf(f.r.method, sizeof f.r.method, "%.*s", (int)(sp1 - h), h);
    char *target = sp1 + 1; *sp2 = 0;
    char *q = strchr(target, '?');
    if (q) { *q = 0; parse_pairs(&f, q + 1, strlen(q + 1)); }
    snprintf(f.r.path, sizeof f.r.path, "%s", target);
    /* headers */
    size_t clen = 0; int form = 0;
    for (char *line = strstr(sp2 + 1, "\r\n"); line; ) {
        line += 2;
        char *nl = strstr(line, "\r\n"); if (nl) *nl = 0;
        char *colon = strchr(line, ':');
        if (colon) {
            *colon = 0; char *v = colon + 1; while (*v == ' ') v++;
            if (!strcasecmp(line, "Content-Length")) clen = (size_t)strtoull(v, NULL, 10);
            else if (!strcasecmp(line, "X-Card-Pull-Token")) snprintf(f.r.token, sizeof f.r.token, "%s", v);
            else if (!strcasecmp(line, "Host")) snprintf(f.r.host, sizeof f.r.host, "%s", v);
            else if (!strcasecmp(line, "Content-Type") && strstr(v, "x-www-form-urlencoded")) form = 1;
        }
        line = nl;
    }
    if (clen > 64u << 20) { resp_error(&resp, 413, "request too large"); goto send; }
    {
        char *body = malloc(clen + 1);
        if (!body) goto send;
        size_t have = n - hdr_len; if (have > clen) have = clen;
        memcpy(body, h + hdr_len, have);
        while (have < clen) { int k = (int)recv(c, body + have, (int)(clen - have), 0); if (k <= 0) break; have += (size_t)k; }
        body[have] = 0;
        f.r.body = body; f.r.body_len = have;
        if (form) parse_pairs(&f, body, have);
    }
    handler(&f.r, &resp);
send:
    {
        char head[512];
        int hl = snprintf(head, sizeof head, "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\n"
                          "Cache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\nConnection: close\r\n\r\n",
                          resp.status ? resp.status : 500, status_text(resp.status), resp.type ? resp.type : "text/plain", resp.body.n);
        if (send_all(c, head, (size_t)hl) == 0 && resp.body.n) send_all(c, resp.body.p, resp.body.n);
    }
    buf_free(&resp.body);
    for (int i = 0; i < f.np; i++) { free(f.p[i].k); free(f.p[i].v); }
    free(f.p); free(f.r.body); free(h);
#ifdef _WIN32
    shutdown(c, SD_SEND);
#else
    shutdown(c, SHUT_WR);
#endif
    CLOSESOCK(c);
}

void server_loop(void (*handler)(request *, response *), int (*idle)(void)) {
    for (;;) {
        fd_set rs; FD_ZERO(&rs); FD_SET(g_listen, &rs);
        struct timeval tv = { 1, 0 };
        int k = select((int)g_listen + 1, &rs, NULL, NULL, &tv);
        if (k > 0) {
            sock_t c = accept(g_listen, NULL, NULL);
#ifndef _WIN32
            if (c != INVALID_SOCKET) fcntl(c, F_SETFD, FD_CLOEXEC);
#endif
            if (c != INVALID_SOCKET) {
                /* A connection that never sends its request (a browser's spare one) mustn't hold up the rest. */
#ifdef _WIN32
                DWORD ms = 10000; setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, (const char *)&ms, sizeof ms);
#else
                struct timeval to = { 10, 0 }; setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &to, sizeof to);
#endif
                handle_conn(c, handler);
            }
        }
        if (idle && idle()) break;
    }
    CLOSESOCK(g_listen);
}

/* ============================================================== platform */

uint64_t now_ms(void) {
#ifdef _WIN32
    return (uint64_t)GetTickCount64();
#else
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u;
#endif
}

void sleep_ms(int ms) {
#ifdef _WIN32
    Sleep((DWORD)ms);
#else
    struct timespec t = { ms / 1000, (long)(ms % 1000) * 1000000L }; nanosleep(&t, NULL);
#endif
}

void random_token(char *dst, size_t n) {
    static const char hex[] = "0123456789abcdef";
    unsigned char r[24]; memset(r, 0, sizeof r);
#ifdef _WIN32
    for (size_t i = 0; i < sizeof r; i++) { unsigned int v = 0; rand_s(&v); r[i] = (unsigned char)v; }
#else
    FILE *f = fopen("/dev/urandom", "rb");
    if (!f || fread(r, 1, sizeof r, f) != sizeof r) { for (size_t i = 0; i < sizeof r; i++) r[i] = (unsigned char)(rand() ^ (int)now_ms() >> (i % 8)); }
    if (f) fclose(f);
#endif
    size_t k = 0;
    for (size_t i = 0; i < sizeof r && k + 2 < n; i++) { dst[k++] = hex[r[i] >> 4]; dst[k++] = hex[r[i] & 15]; }
    dst[k] = 0;
}

void path_normalize(char *p) {
#ifdef _WIN32
    for (char *c = p; *c; c++) if (*c == '\\') *c = '/';
#endif
    size_t l = strlen(p);
    while (l > 1 && p[l - 1] == '/' && !(l == 3 && p[1] == ':')) p[--l] = 0;   /* keep "/" and "C:/" */
}

void mkdirs(const char *path) {
    char t[1024]; snprintf(t, sizeof t, "%s", path);
    for (char *p = t + 1; *p; p++)
        if ((*p == '/' || *p == '\\') && p[-1] != ':') {
            char s = *p; *p = 0;
#ifdef _WIN32
            _mkdir(t);
#else
            mkdir(t, 0755);
#endif
            *p = s;
        }
#ifdef _WIN32
    _mkdir(t);
#else
    mkdir(t, 0755);
#endif
}

void home_dir(char *dst, size_t n) {
#ifdef _WIN32
    const char *h = getenv("USERPROFILE");
#else
    const char *h = getenv("HOME");
    if (!h || !*h) { struct passwd *pw = getpwuid(getuid()); h = pw ? pw->pw_dir : "/"; }
#endif
    snprintf(dst, n, "%s", h && *h ? h : "/");
    path_normalize(dst);
}

void config_dir(char *dst, size_t n) {
#ifdef _WIN32
    const char *a = getenv("APPDATA");
    snprintf(dst, n, "%s/Card Pull", a && *a ? a : ".");
#elif defined(__APPLE__)
    char h[512]; home_dir(h, sizeof h);
    snprintf(dst, n, "%s/Library/Application Support/Card Pull Desktop", h);
#else
    const char *x = getenv("XDG_CONFIG_HOME");
    char h[512]; home_dir(h, sizeof h);
    if (x && *x) snprintf(dst, n, "%s/card-pull", x); else snprintf(dst, n, "%s/.config/card-pull", h);
#endif
    path_normalize(dst);
    mkdirs(dst);
}

#ifndef _WIN32
static int spawn(const char *file, char *const argv[]) {
    pid_t pid;
    return posix_spawnp(&pid, file, NULL, NULL, argv, environ) == 0 ? 0 : -1;
}
static int in_path(const char *name) {
    const char *p = getenv("PATH"); if (!p) return 0;
    char dir[1024];
    while (*p) {
        const char *e = strchr(p, ':'); size_t l = e ? (size_t)(e - p) : strlen(p);
        snprintf(dir, sizeof dir, "%.*s/%s", (int)l, p, name);
        if (access(dir, X_OK) == 0) return 1;
        if (!e) break;
        p = e + 1;
    }
    return 0;
}
#endif

void open_app_window(const char *url) {
    char app[1200]; snprintf(app, sizeof app, "--app=%s", url);
#ifdef _WIN32
    const char *envs[] = { "ProgramFiles(x86)", "ProgramFiles", "LOCALAPPDATA" };
    const char *rel[] = { "Microsoft/Edge/Application/msedge.exe", "Google/Chrome/Application/chrome.exe", "BraveSoftware/Brave-Browser/Application/brave.exe" };
    for (int r = 0; r < 3; r++)
        for (int e = 0; e < 3; e++) {
            const char *base = getenv(envs[e]); if (!base) continue;
            char exe[1024]; snprintf(exe, sizeof exe, "%s/%s", base, rel[r]);
            if (GetFileAttributesA(exe) == INVALID_FILE_ATTRIBUTES) continue;
            char cmd[2600]; snprintf(cmd, sizeof cmd, "\"%s\" %s --window-size=1320,860 --no-first-run --no-default-browser-check", exe, app);
            STARTUPINFOA si; PROCESS_INFORMATION pi; memset(&si, 0, sizeof si); si.cb = sizeof si;
            if (CreateProcessA(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
                CloseHandle(pi.hThread); CloseHandle(pi.hProcess); return;
            }
        }
    ShellExecuteA(NULL, "open", url, NULL, NULL, SW_SHOWNORMAL);
#elif defined(__APPLE__)
    char *argv[] = { "open", (char *)url, NULL }; spawn("open", argv); (void)app;
#else
    const char *browsers[] = { "google-chrome", "google-chrome-stable", "chromium", "chromium-browser", "microsoft-edge",
                               "microsoft-edge-stable", "brave-browser", "vivaldi" };
    for (size_t i = 0; i < sizeof browsers / sizeof *browsers; i++) {
        if (!in_path(browsers[i])) continue;
        char *argv[] = { (char *)browsers[i], app, "--window-size=1320,860", "--no-first-run", "--no-default-browser-check", NULL };
        if (spawn(browsers[i], argv) == 0) return;
    }
    char *argv[] = { "xdg-open", (char *)url, NULL };
    if (spawn("xdg-open", argv) != 0) fprintf(stderr, "Open %s in your browser.\n", url);
#endif
}

void open_url(const char *url) {
#ifdef _WIN32
    ShellExecuteA(NULL, "open", url, NULL, NULL, SW_SHOWNORMAL);
#elif defined(__APPLE__)
    char *argv[] = { "open", (char *)url, NULL }; spawn("open", argv);
#else
    char *argv[] = { "xdg-open", (char *)url, NULL }; spawn("xdg-open", argv);
#endif
}

void reveal_in_file_manager(const char *path) {
#ifdef _WIN32
    char p[1024]; snprintf(p, sizeof p, "%s", path);
    for (char *c = p; *c; c++) if (*c == '/') *c = '\\';
    ShellExecuteA(NULL, "open", p, NULL, NULL, SW_SHOWNORMAL);
#elif defined(__APPLE__)
    char *argv[] = { "open", (char *)path, NULL }; spawn("open", argv);
#else
    char *argv[] = { "xdg-open", (char *)path, NULL }; spawn("xdg-open", argv);
#endif
}

static int is_dir(const char *p) { struct stat st; return stat(p, &st) == 0 && S_ISDIR(st.st_mode); }

int list_roots(char roots[][512], const char *labels[], int max) {
    int n = 0;
    char h[512]; home_dir(h, sizeof h);
    if (n < max) { snprintf(roots[n], 512, "%s", h); labels[n++] = "Home"; }
    char d[600]; snprintf(d, sizeof d, "%s/Desktop", h);
    if (n < max && is_dir(d)) { snprintf(roots[n], 512, "%s", d); labels[n++] = "Desktop"; }
#ifdef _WIN32
    DWORD m = GetLogicalDrives();
    for (int i = 0; i < 26 && n < max; i++) if (m & (1u << i)) {
        snprintf(roots[n], 512, "%c:/", 'A' + i);
        labels[n++] = "Drive";
    }
#else
    if (n < max) { snprintf(roots[n], 512, "/"); labels[n++] = "Computer"; }
    const char *u = getenv("USER");
    char p[600];
#ifdef __APPLE__
    if (n < max) { snprintf(roots[n], 512, "/Volumes"); labels[n++] = "Volumes"; }
#else
    if (u) {
        snprintf(p, sizeof p, "/media/%s", u); if (n < max && is_dir(p)) { snprintf(roots[n], 512, "%s", p); labels[n++] = "Media"; }
        snprintf(p, sizeof p, "/run/media/%s", u); if (n < max && is_dir(p)) { snprintf(roots[n], 512, "%s", p); labels[n++] = "Media"; }
    }
    if (n < max && is_dir("/mnt")) { snprintf(roots[n], 512, "/mnt"); labels[n++] = "Mounts"; }
#endif
#endif
    return n;
}

void volume_name(const char *path, char *out, size_t n) {
    char p[1024]; snprintf(p, sizeof p, "%s", path);
    size_t l = strlen(p);
    while (l > 1 && (p[l - 1] == '/' || p[l - 1] == '\\')) p[--l] = 0;
#ifdef _WIN32
    if (l == 2 && p[1] == ':') {
        char rootdir[4] = { p[0], ':', '\\', 0 }, lab[MAX_PATH + 1] = "";
        if (GetVolumeInformationA(rootdir, lab, sizeof lab, NULL, NULL, NULL, NULL, 0) && *lab) snprintf(out, n, "%s", lab);
        else snprintf(out, n, "%s", p);
        return;
    }
#endif
    const char *e = strrchr(p, '/');
#ifdef _WIN32
    const char *e2 = strrchr(p, '\\'); if (e2 > e) e = e2;
#endif
    snprintf(out, n, "%s", e && e[1] ? e + 1 : p);
}

int card_search_roots(char roots[][512], int max) {
    int n = 0;
#ifdef _WIN32
    DWORD m = GetLogicalDrives();
    for (int i = 2; i < 26 && n < max; i++) if (m & (1u << i)) snprintf(roots[n++], 512, "%c:/", 'A' + i);
#else
    const char *u = getenv("USER");
    char bases[4][300]; int nb = 0;
#ifdef __APPLE__
    snprintf(bases[nb++], 300, "/Volumes");
#else
    if (u) { snprintf(bases[nb++], 300, "/media/%s", u); snprintf(bases[nb++], 300, "/run/media/%s", u); }
    snprintf(bases[nb++], 300, "/media"); snprintf(bases[nb++], 300, "/mnt");
#endif
    for (int b = 0; b < nb; b++) {
        DIR *d = opendir(bases[b]); if (!d) continue;
        struct dirent *e;
        while ((e = readdir(d)) && n < max) {
            if (e->d_name[0] == '.') continue;
            char p[600]; snprintf(p, sizeof p, "%s/%s", bases[b], e->d_name);
            if (!is_dir(p)) continue;
            int dup = 0; for (int i = 0; i < n; i++) if (!strcmp(roots[i], p)) dup = 1;
            if (!dup) snprintf(roots[n++], 512, "%s", p);
        }
        closedir(d);
    }
#endif
    return n;
}

/* ---------------------------------------------------------------- threads */
struct cp_mutex_s { pthread_mutex_t m; };
cp_mutex *mutex_new(void) { cp_mutex *m = calloc(1, sizeof *m); if (m) pthread_mutex_init(&m->m, NULL); return m; }
void mutex_lock(cp_mutex *m) { pthread_mutex_lock(&m->m); }
void mutex_unlock(cp_mutex *m) { pthread_mutex_unlock(&m->m); }
int thread_start(thread_fn fn, void *arg) {
    pthread_t t;
    if (pthread_create(&t, NULL, fn, arg)) return -1;
    pthread_detach(t);
    return 0;
}

/* ======================================================= in-place update helper */

#ifdef _WIN32
static const char UPDATE_PS1[] =
"# Card Pull update: download the new version, then (once Card Pull has quit) copy it over\n"
"# this copy and start it again. Progress goes to status.txt for the app to show.\n"
"param([int]$ProcId, [string]$Exe, [string]$Work, [string]$Token, [int]$Port, [string]$Url, [string]$ZipPath, [switch]$NoLaunch)\n"
"$ErrorActionPreference = 'Stop'\n"
"$status = Join-Path $Work 'status.txt'\n"
"function Say($s) { Set-Content -LiteralPath $status -Value $s -Encoding ascii }\n"
"$quit = $false\n"
"try {\n"
"  $zip = Join-Path $Work 'update.zip'\n"
"  if ($ZipPath) { Copy-Item -LiteralPath $ZipPath -Destination $zip }\n"
"  else {\n"
"    Say 'downloading 0'\n"
"    Add-Type -AssemblyName System.Net.Http\n"
"    [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12\n"
"    $client = New-Object System.Net.Http.HttpClient\n"
"    $resp = $client.GetAsync($Url, [System.Net.Http.HttpCompletionOption]::ResponseHeadersRead).Result\n"
"    if (-not $resp.IsSuccessStatusCode) { throw ('GitHub answered ' + [int]$resp.StatusCode) }\n"
"    $total = $resp.Content.Headers.ContentLength\n"
"    $in = $resp.Content.ReadAsStreamAsync().Result\n"
"    $out = [IO.File]::Create($zip)\n"
"    $buf = New-Object byte[] 262144; $got = 0; $last = [DateTime]::Now\n"
"    while (($n = $in.Read($buf, 0, $buf.Length)) -gt 0) {\n"
"      $out.Write($buf, 0, $n); $got += $n\n"
"      if ($total -and ([DateTime]::Now - $last).TotalMilliseconds -gt 250) { Say ('downloading ' + [int](100 * $got / $total)); $last = [DateTime]::Now }\n"
"    }\n"
"    $out.Close(); $in.Close()\n"
"  }\n"
"  Say 'unpacking'\n"
"  $new = Join-Path $Work 'new'\n"
"  Expand-Archive -LiteralPath $zip -DestinationPath $new -Force\n"
"  $found = Get-ChildItem -LiteralPath $new -Recurse -Filter 'CardPull.exe' | Select-Object -First 1\n"
"  if (-not $found) { throw \"The download didn't contain Card Pull.\" }\n"
"  Say 'ready'\n"
"  for ($i = 0; $i -lt 300; $i++) { if (-not (Get-Process -Id $ProcId -ErrorAction SilentlyContinue)) { break }; Start-Sleep -Milliseconds 200 }\n"
"  $quit = $true\n"
"  $dest = Split-Path -Parent $Exe\n"
"  $backup = Join-Path $Work 'old'\n"
"  New-Item -ItemType Directory -Force -Path $backup | Out-Null\n"
"  $items = Get-ChildItem -LiteralPath $found.DirectoryName\n"
"  try {\n"
"    foreach ($it in $items) {\n"
"      $target = Join-Path $dest $it.Name\n"
"      if (Test-Path -LiteralPath $target) { Copy-Item -LiteralPath $target -Destination $backup -Recurse -Force }\n"
"      Copy-Item -LiteralPath $it.FullName -Destination $dest -Recurse -Force\n"
"    }\n"
"    Say 'done'\n"
"  } catch {\n"
"    Get-ChildItem -LiteralPath $backup | ForEach-Object { Copy-Item -LiteralPath $_.FullName -Destination $dest -Recurse -Force }\n"
"    throw\n"
"  }\n"
"} catch { Say ('failed ' + $_.Exception.Message) }\n"
"if ($quit -and -not $NoLaunch) { Start-Process -FilePath $Exe -ArgumentList '--resume', $Token, '--port', $Port }\n";
#else
static const char UPDATE_SH[] =
"#!/bin/sh\n"
"# Card Pull update (AppImage): download the new AppImage, then swap it in once Card Pull\n"
"# has quit and start it again. Progress goes to status.txt for the app to show.\n"
"PID=\"$1\"; APP=\"$2\"; WORK=\"$3\"; TOKEN=\"$4\"; PORT=\"$5\"; URL=\"$6\"\n"
"S=\"$WORK/status.txt\"; NEW=\"$WORK/new.AppImage\"\n"
"say() { printf '%s\\n' \"$1\" > \"$S.tmp\" && mv -f \"$S.tmp\" \"$S\"; }\n"
"say 'downloading 0'\n"
"if command -v curl >/dev/null 2>&1; then\n"
"  TOTAL=$(curl -sIL \"$URL\" | tr -d '\\r' | awk 'tolower($1)==\"content-length:\" {n=$2} END {print n+0}')\n"
"  curl -fsSL -o \"$NEW\" \"$URL\" & DL=$!\n"
"else\n"
"  TOTAL=0; wget -q -O \"$NEW\" \"$URL\" & DL=$!\n"
"fi\n"
"while kill -0 \"$DL\" 2>/dev/null; do\n"
"  if [ \"${TOTAL:-0}\" -gt 0 ] && [ -f \"$NEW\" ]; then GOT=$(wc -c < \"$NEW\"); say \"downloading $((GOT * 100 / TOTAL))\"; fi\n"
"  sleep 0.3\n"
"done\n"
"if ! wait \"$DL\" || [ ! -s \"$NEW\" ]; then say \"failed Couldn't download the update.\"; exit 1; fi\n"
"if [ \"$(head -c 4 \"$NEW\" | tail -c 3)\" != ELF ]; then say \"failed The download isn't a Card Pull AppImage.\"; exit 1; fi\n"
"chmod +x \"$NEW\"\n"
"say ready\n"
"gone() { ! kill -0 \"$PID\" 2>/dev/null || [ \"$(ps -o stat= -p \"$PID\" 2>/dev/null | cut -c1)\" = Z ]; }\n"
"i=0; while ! gone && [ $i -lt 300 ]; do sleep 0.2; i=$((i + 1)); done\n"
"if mv -f \"$NEW\" \"$APP\"; then say done; else say \"failed Couldn't replace $APP.\"; fi\n"
"nohup \"$APP\" --resume \"$TOKEN\" --port \"$PORT\" >/dev/null 2>&1 &\n";
#endif

int self_update_start(const char *work, const char *url, const char *token, int port, char *err, size_t n) {
    char script[1400];
#ifdef _WIN32
    char exe[1024];
    DWORD l = GetModuleFileNameA(NULL, exe, sizeof exe);
    if (!l || l >= sizeof exe) { snprintf(err, n, "Couldn't find Card Pull's own file."); return -1; }
    snprintf(script, sizeof script, "%s\\update.ps1", work);
    FILE *f = fopen(script, "wb");
    if (!f) { snprintf(err, n, "Couldn't write the update helper."); return -1; }
    fputs(UPDATE_PS1, f); fclose(f);
    char cmd[6000];
    snprintf(cmd, sizeof cmd,
             "powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -WindowStyle Hidden -File \"%s\" "
             "-ProcId %lu -Exe \"%s\" -Work \"%s\" -Token %s -Port %d -Url \"%s\"",
             script, (unsigned long)GetCurrentProcessId(), exe, work, token, port, url);
    STARTUPINFOA si; PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof si); si.cb = sizeof si;
    memset(&pi, 0, sizeof pi);
    if (!CreateProcessA(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP, NULL, NULL, &si, &pi)) {
        snprintf(err, n, "Couldn't start PowerShell for the update."); return -1;
    }
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    return 0;
#else
    const char *app = getenv("APPIMAGE");
    if (!app || !*app) return 1;                                  /* only the AppImage can replace itself */
    char dir[1024]; snprintf(dir, sizeof dir, "%s", app);
    char *slash = strrchr(dir, '/'); if (slash) *slash = 0;
    if (access(dir, W_OK) != 0 || access(app, W_OK) != 0) return 1;
    if (!in_path("curl") && !in_path("wget")) return 1;
    snprintf(script, sizeof script, "%s/update.sh", work);
    FILE *f = fopen(script, "wb");
    if (!f) { snprintf(err, n, "Couldn't write the update helper."); return -1; }
    fputs(UPDATE_SH, f); fclose(f);
    char pid[24], prt[16];
    snprintf(pid, sizeof pid, "%ld", (long)getpid()); snprintf(prt, sizeof prt, "%d", port);
    char *argv[] = { "sh", script, pid, (char *)app, (char *)work, (char *)token, prt, (char *)url, NULL };
    if (spawn("sh", argv) != 0) { snprintf(err, n, "Couldn't start the update helper."); return -1; }
    return 0;
#endif
}

/* Tests: write the update helper script to a file (Windows: PowerShell; elsewhere: sh). */
int self_update_write_script(const char *path) {
    FILE *f = fopen(path, "wb"); if (!f) return -1;
#ifdef _WIN32
    fputs(UPDATE_PS1, f);
#else
    fputs(UPDATE_SH, f);
#endif
    fclose(f); return 0;
}

/* ======================================================= crash report */
/* If Card Pull crashes, write what happened to crash.log in its settings folder; the next
   launch tells the user and points at it. */
static char g_crash_path[1100], g_crash_head[300];
#ifdef _WIN32
static LONG WINAPI crash_filter(EXCEPTION_POINTERS *e) {
    HANDLE f = CreateFileA(g_crash_path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f != INVALID_HANDLE_VALUE) {
        void *addr = e->ExceptionRecord->ExceptionAddress;
        HMODULE m = NULL; char mod[MAX_PATH] = "";
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)addr, &m) && m)
            GetModuleFileNameA(m, mod, sizeof mod);
        char s[1600];
        int n = snprintf(s, sizeof s, "%sException 0x%08lx at %s+0x%llx\r\n", g_crash_head, (unsigned long)e->ExceptionRecord->ExceptionCode,
                         mod[0] ? mod : "?", (unsigned long long)((char *)addr - (char *)m));
        DWORD w; WriteFile(f, s, (DWORD)n, &w, NULL); CloseHandle(f);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}
void crash_report_install(const char *path, const char *head) {
    snprintf(g_crash_path, sizeof g_crash_path, "%s", path); snprintf(g_crash_head, sizeof g_crash_head, "%s", head);
    SetUnhandledExceptionFilter(crash_filter);
}
#else
static void crash_handler(int sig) {
    int fd = open(g_crash_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
        const char *what = sig == SIGSEGV ? "SIGSEGV (bad memory access)" : sig == SIGBUS ? "SIGBUS (bad memory access)"
                         : sig == SIGFPE ? "SIGFPE (arithmetic error)" : sig == SIGILL ? "SIGILL (illegal instruction)" : "SIGABRT (aborted)";
        ssize_t r = write(fd, g_crash_head, strlen(g_crash_head)); r = write(fd, what, strlen(what)); r = write(fd, "\n", 1); (void)r;
#if defined(__GLIBC__) || defined(__APPLE__)
        void *bt[64]; int k = backtrace(bt, 64); backtrace_symbols_fd(bt, k, fd);
#endif
        close(fd);
    }
    signal(sig, SIG_DFL); raise(sig);
}
void crash_report_install(const char *path, const char *head) {
    snprintf(g_crash_path, sizeof g_crash_path, "%s", path); snprintf(g_crash_head, sizeof g_crash_head, "%s", head);
#if defined(__GLIBC__) || defined(__APPLE__)
    { void *bt[2]; backtrace(bt, 2); }          /* load what backtrace needs now, not inside the handler */
#endif
    int sigs[] = { SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGABRT };
    for (size_t i = 0; i < sizeof sigs / sizeof *sigs; i++) {
        struct sigaction sa; memset(&sa, 0, sizeof sa); sa.sa_handler = crash_handler; sa.sa_flags = SA_RESETHAND;
        sigaction(sigs[i], &sa, NULL);
    }
}
#endif

/* Processor cores (at least 1). */
int cpu_count(void) {
#ifdef _WIN32
    SYSTEM_INFO si; GetSystemInfo(&si); return si.dwNumberOfProcessors > 0 ? (int)si.dwNumberOfProcessors : 1;
#else
    long n = sysconf(_SC_NPROCESSORS_ONLN); return n > 0 ? (int)n : 1;
#endif
}

/* ------------------------------------------------------------------ eject */

#ifndef _WIN32
#include <sys/wait.h>
/* Runs a program (argv[0] looked up on PATH) and waits; its error output goes to err. */
static int run_wait(char *const argv[], char *err, size_t errlen) {
    int fd[2]; if (pipe(fd)) return -1;
    posix_spawn_file_actions_t fa; posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_adddup2(&fa, fd[1], 2);
    posix_spawn_file_actions_adddup2(&fa, fd[1], 1);
    posix_spawn_file_actions_addclose(&fa, fd[0]);
    pid_t pid; int rc = posix_spawnp(&pid, argv[0], &fa, NULL, argv, environ);
    posix_spawn_file_actions_destroy(&fa);
    close(fd[1]);
    size_t k = 0; char b[512]; ssize_t r;
    while ((r = read(fd[0], b, sizeof b)) > 0) if (err && k + 1 < errlen) {
        size_t c = (size_t)r < errlen - 1 - k ? (size_t)r : errlen - 1 - k; memcpy(err + k, b, c); k += c;
    }
    close(fd[0]);
    if (err && errlen) { err[k] = 0; while (k && (err[k - 1] == '\n' || err[k - 1] == ' ')) err[--k] = 0; }
    if (rc) return -1;
    int st = 0; if (waitpid(pid, &st, 0) < 0) return -1;
    return WIFEXITED(st) && WEXITSTATUS(st) == 0 ? 0 : -1;
}
#endif

#ifdef __linux__
/* /proc/self/mounts escapes spaces and the like as \040 */
static void unescape_mount(char *s) {
    char *o = s;
    for (char *p = s; *p; p++) {
        if (p[0] == '\\' && isdigit((unsigned char)p[1]) && isdigit((unsigned char)p[2]) && isdigit((unsigned char)p[3])) {
            *o++ = (char)((p[1] - '0') * 64 + (p[2] - '0') * 8 + (p[3] - '0')); p += 3;
        } else *o++ = *p;
    }
    *o = 0;
}

/* The disk a partition is on: sdb1 -> sdb, mmcblk0p1 -> mmcblk0, nvme0n1p2 -> nvme0n1. */
static void disk_of(const char *part, char *disk, size_t n) {
    snprintf(disk, n, "%s", part);
    size_t l = strlen(disk);
    if (!strncmp(disk, "mmcblk", 6) || !strncmp(disk, "nvme", 4) || !strncmp(disk, "loop", 4)) {
        char *p = strrchr(disk, 'p');
        if (p && p > disk + 3 && isdigit((unsigned char)p[1])) *p = 0;
    } else while (l && isdigit((unsigned char)disk[l - 1])) disk[--l] = 0;
}
#endif

int volume_root(const char *path, char *root, size_t n) {
    root[0] = 0;
#ifdef _WIN32
    char r[MAX_PATH];
    if (!GetVolumePathNameA(path, r, sizeof r)) return -1;
    snprintf(root, n, "%s", r);
    return 0;
#elif defined(__linux__)
    FILE *f = fopen("/proc/self/mounts", "r");
    if (!f) return -1;
    char line[2048]; size_t best = 0;
    while (fgets(line, sizeof line, f)) {
        char dev[512], mnt[1024];
        if (sscanf(line, "%511s %1023s", dev, mnt) != 2) continue;
        unescape_mount(mnt);
        size_t l = strlen(mnt);
        if (strncmp(path, mnt, l) || (l > 1 && path[l] && path[l] != '/')) continue;
        if (l >= best) { best = l; snprintf(root, n, "%s", mnt); }
    }
    fclose(f);
    return root[0] ? 0 : -1;
#else
    struct stat a, b; char cur[1024], up[1024];
    snprintf(cur, sizeof cur, "%s", path);
    if (stat(cur, &a)) return -1;
    for (;;) {                                    /* walk up until the device changes */
        snprintf(up, sizeof up, "%s", cur);
        char *e = strrchr(up, '/');
        if (!e) break;
        if (e == up) e[1] = 0; else *e = 0;
        if (stat(up, &b) || b.st_dev != a.st_dev || !strcmp(up, cur)) break;
        snprintf(cur, sizeof cur, "%s", up);
        if (!strcmp(cur, "/")) break;
    }
    snprintf(root, n, "%s", cur);
    return 0;
#endif
}

/* Linux: the device mounted at root, and whether it's a removable card or drive. */
#ifdef __linux__
static int linux_device(const char *root, char *real, size_t rn, char *disk, size_t dn, char *msg, size_t n) {
    if (!strcmp(root, "/") || !strncmp(root, "/boot", 5) || !strcmp(root, "/home") || !strncmp(root, "/usr", 4) || !strncmp(root, "/var", 4)) {
        snprintf(msg, n, "it's on the computer's own disk, not a card"); return -1;
    }
    char dev[512] = "";
    FILE *f = fopen("/proc/self/mounts", "r");
    if (f) {
        char line[2048];
        while (fgets(line, sizeof line, f)) {
            char d[512], m[1024];
            if (sscanf(line, "%511s %1023s", d, m) == 2) { unescape_mount(m); if (!strcmp(m, root)) snprintf(dev, sizeof dev, "%s", d); }
        }
        fclose(f);
    }
    if (strncmp(dev, "/dev/", 5)) { snprintf(msg, n, "it isn't on a card or drive Card Pull can eject"); return -1; }
    if (!realpath(dev, real)) snprintf(real, rn, "%s", dev);
    char sysp[300], link[1024] = "";
    disk_of(strrchr(real, '/') + 1, disk, dn);
    snprintf(sysp, sizeof sysp, "/sys/block/%s/removable", disk);
    int removable = 0;
    FILE *rf = fopen(sysp, "r"); if (rf) { removable = fgetc(rf) == '1'; fclose(rf); }
    snprintf(sysp, sizeof sysp, "/sys/block/%s", disk);
    ssize_t ll = readlink(sysp, link, sizeof link - 1); if (ll > 0) link[ll] = 0;
    if (!removable && !strstr(link, "/usb") && !strstr(link, "/mmc")) { snprintf(msg, n, "it isn't on a removable card or drive"); return -1; }
    return 0;
}
#endif

int volume_check(const char *root, char *msg, size_t n) {
    msg[0] = 0;
#ifdef _WIN32
    char sys[MAX_PATH] = "";
    GetWindowsDirectoryA(sys, sizeof sys);
    if (!root[0] || (sys[0] && toupper((unsigned char)sys[0]) == toupper((unsigned char)root[0]) && root[1] == ':')) {
        snprintf(msg, n, "it's on the computer's own disk (%c:), not a card", root[0] ? root[0] : 'C'); return -1;
    }
    UINT type = GetDriveTypeA(root);
    if (type != DRIVE_REMOVABLE && type != DRIVE_FIXED) { snprintf(msg, n, "it isn't on a card or drive Card Pull can eject"); return -1; }
    return 0;
#elif defined(__linux__)
    char real[512], disk[128];
    return linux_device(root, real, sizeof real, disk, sizeof disk, msg, n);
#else
    if (!strcmp(root, "/") || strncmp(root, "/Volumes/", 9)) { snprintf(msg, n, "it's on the computer's own disk, not a card"); return -1; }
    return 0;
#endif
}

int volume_eject(const char *root, char *msg, size_t n) {
    if (volume_check(root, msg, n)) return -1;
#ifdef _WIN32
    char dev[16]; snprintf(dev, sizeof dev, "\\\\.\\%c:", root[0]);
    HANDLE h = CreateFileA(dev, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) { snprintf(msg, n, "can't open %c: (error %lu)", root[0], GetLastError()); return -1; }
    DWORD got; int locked = 0;
    for (int i = 0; i < 20 && !locked; i++) {                  /* other programs may still have files open */
        if (DeviceIoControl(h, FSCTL_LOCK_VOLUME, NULL, 0, NULL, 0, &got, NULL)) locked = 1;
        else Sleep(250);
    }
    if (!locked) { CloseHandle(h); snprintf(msg, n, "something is still using %c: (close any window or program showing its files)", root[0]); return -1; }
    if (!DeviceIoControl(h, FSCTL_DISMOUNT_VOLUME, NULL, 0, NULL, 0, &got, NULL)) {
        CloseHandle(h); snprintf(msg, n, "couldn't dismount %c: (error %lu)", root[0], GetLastError()); return -1;
    }
    PREVENT_MEDIA_REMOVAL pmr = { FALSE };
    DeviceIoControl(h, IOCTL_STORAGE_MEDIA_REMOVAL, &pmr, sizeof pmr, NULL, 0, &got, NULL);
    DeviceIoControl(h, IOCTL_STORAGE_EJECT_MEDIA, NULL, 0, NULL, 0, &got, NULL);   /* card readers; a USB drive is safe once dismounted */
    CloseHandle(h);
    return 0;
#elif defined(__linux__)
    char real[512], disk[128];
    if (linux_device(root, real, sizeof real, disk, sizeof disk, msg, n)) return -1;
    char err[512] = "";
    int ok = -1;
    for (int i = 0; i < 12 && ok; i++) {                       /* files just closed can keep it busy a moment */
        char *u[] = { "udisksctl", "unmount", "--no-user-interaction", "-b", real, NULL };
        ok = run_wait(u, err, sizeof err);
        if (ok) { char *g[] = { "gio", "mount", "-u", (char *)root, NULL }; ok = run_wait(g, err, sizeof err); }
        if (ok) { char *m[] = { "umount", (char *)root, NULL }; ok = run_wait(m, err, sizeof err); }
        if (ok) usleep(250000);
    }
    if (ok) { snprintf(msg, n, "%s", err[0] ? err : "it's still in use"); return -1; }
    char whole[160]; snprintf(whole, sizeof whole, "/dev/%s", disk);
    char *p[] = { "udisksctl", "power-off", "--no-user-interaction", "-b", whole, NULL };
    char ignore[256]; run_wait(p, ignore, sizeof ignore);     /* if it can: the card reader's light goes off */
    return 0;
#else
    char err[512] = ""; int ok = -1;
    for (int i = 0; i < 12 && ok; i++) {
        char *d[] = { "diskutil", "eject", (char *)root, NULL };
        ok = run_wait(d, err, sizeof err);
        if (ok) usleep(250000);
    }
    if (ok) { snprintf(msg, n, "%s", err[0] ? err : "it's still in use"); return -1; }
    return 0;
#endif
}
