/* Card Pull for Windows and Linux: a small local web server around the CardPull core.
   The window is the app's own page, opened in an Edge/Chrome "app" window (or the
   default browser) on http://127.0.0.1:<port>/?t=<token>. Every API call must carry
   the token, and the server only listens on the loopback address. */
#ifndef CP_DESKTOP_H
#define CP_DESKTOP_H
#include <stddef.h>
#include <stdint.h>
#include <stdarg.h>

#include "cp_version.h"
#define CARD_PULL_VERSION CP_VERSION     /* tools/set_version.sh sets it */
#ifndef CARD_PULL_COMMIT
#define CARD_PULL_COMMIT "local"     /* set by the Makefile: the git commit this was built from */
#endif
#define CARD_PULL_REPO "gfssound/card-pull"

/* Writes crash details to path (head first) if Card Pull crashes. */
void crash_report_install(const char *path, const char *head);

/* ---------------------------------------------------------------- buffer */
typedef struct { char *p; size_t n, cap; } buf;
void buf_add(buf *b, const void *s, size_t n);
void buf_str(buf *b, const char *s);
void buf_fmt(buf *b, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void buf_free(buf *b);
/* JSON pieces */
void js_str(buf *b, const char *s);                 /* quoted + escaped */
void js_key(buf *b, const char *k);                 /* "k": (adds a leading comma when needed) */
void js_kstr(buf *b, const char *k, const char *v);
void js_kint(buf *b, const char *k, long long v);
void js_knum(buf *b, const char *k, double v);
void js_kbool(buf *b, const char *k, int v);
void js_open(buf *b, char c);                       /* '{' or '[' */
void js_close(buf *b, char c);
void js_comma(buf *b);                              /* before an array element */

/* --------------------------------------------------------------- request */
typedef struct {
    char method[8];
    char path[256];
    char *query;            /* raw query string (decoded by req_param) */
    char *body; size_t body_len;
    char token[80];         /* X-Card-Pull-Token header */
    char host[128];
} request;
/* Value of a form/query field (first match), decoded; NULL if missing. Returned
   strings live until the request is finished. */
const char *req_param(request *r, const char *name);
/* All values of a repeated field. Returns count; values valid until request end. */
int req_params(request *r, const char *name, const char **out, int max);
int req_int(request *r, const char *name, int def);
double req_num(request *r, const char *name, double def);

typedef struct {
    int status;
    const char *type;
    buf body;
} response;
void resp_json(response *s, buf *b);   /* takes ownership of b */
void resp_error(response *s, int status, const char *msg);

/* ---------------------------------------------------------------- server */
int  server_start(int *port);                         /* binds 127.0.0.1:<random> */
void server_loop(void (*handler)(request *, response *), int (*idle)(void));

/* -------------------------------------------------------------- platform */
uint64_t now_ms(void);
void     sleep_ms(int ms);
void     random_token(char *dst, size_t n);
void     config_dir(char *dst, size_t n);             /* created if missing */
void     home_dir(char *dst, size_t n);
void     open_app_window(const char *url);
void     reveal_in_file_manager(const char *path);
void     open_url(const char *url);                   /* default browser */
/* In-place update: writes and starts (hidden, detached) the helper that downloads the new
   version into work/, reports in work/status.txt, and once this process has quit, swaps
   the new files in and starts Card Pull again with --resume token --port port.
   Returns 0 started, 1 can't update in place here (use the browser), -1 error. */
int      self_update_start(const char *work, const char *url, const char *token, int port, char *err, size_t n);
int      server_start_at(int *port, int prefer);
void     mkdirs(const char *path);
int      self_update_write_script(const char *path);   /* tests */         /* prefer: a port to try first, or 0 */
/* Places to look for cards / start browsing: drive letters on Windows; /, home,
   /media/<user>, /run/media/<user>, /mnt on Linux; /Volumes on macOS. */
int      list_roots(char roots[][512], const char *labels[], int max);
int      card_search_roots(char roots[][512], int max);
/* The name a folder goes by in the sidebar: its last path component, or for a Windows drive
   (E:/) the drive's volume label (e.g. Nova_128), else "E:". */
void volume_name(const char *path, char *out, size_t n);
/* The mount point (Windows: the drive root, E:\) a path is on. 0 on success. */
int volume_root(const char *path, char *root, size_t n);
/* Unmounts and ejects the card or drive mounted at root (from volume_root), retrying for a few
   seconds while files are being closed. Refuses system and internal disks. 0 on success, else
   -1 with the reason in msg. Blocks. */
int volume_eject(const char *root, char *msg, size_t n);
/* Whether volume_eject would try: 0, or -1 with the reason (system disk, not removable). */
int volume_check(const char *root, char *msg, size_t n);
void     path_normalize(char *p);                     /* '\' → '/' on Windows; trims trailing '/' */

typedef void *(*thread_fn)(void *);
int      thread_start(thread_fn fn, void *arg);
typedef struct cp_mutex_s cp_mutex;
cp_mutex *mutex_new(void);
void     mutex_lock(cp_mutex *m);
void     mutex_unlock(cp_mutex *m);

/* ------------------------------------------------------------------- UI */
extern const char  ui_html[];
extern const size_t ui_html_len;
int cpu_count(void);                  /* processor cores, at least 1 */

#endif
