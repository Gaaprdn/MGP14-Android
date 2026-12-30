/* libc.c — native SceLibc / SceLibm / SceLibstdcxx (game-shipped libc.suprx replaced) and the
 * sceClib* helpers of SceLibKernel. Everything operates on guest memory; malloc returns guest
 * addresses from a guest heap sized by sceLibcParam (128MB for this game). */
#include "rt.h"
#include "gfmt.h"
#include "rt_setjmp.h"
#include <stdlib.h>
#include <ctype.h>
#include <math.h>
#include <errno.h>

_Static_assert(RT_NID_SETJMP == NID_setjmp, "setjmp nid");
_Static_assert(RT_NID_LONGJMP == NID_longjmp, "longjmp nid");

static GHeap *g_libc_heap;

uint32_t libc_heap_init(void) {
    uint32_t size = g_eboot.libc_heap_size ? g_eboot.libc_heap_size : (64u << 20);
    uint32_t base = mem_region_alloc(0, size, 0x10000);
    g_libc_heap = gheap_create(base, size, "libc");
    RT_LOGI("libc: heap %08x size %u MB", base, size >> 20);
    return base;
}

/* ---------------- var imports: ctype tables ---------------- */
static uint32_t g_ctype_tab, g_tolo_tab, g_toup_tab;
static uint32_t g_file_stdin, g_file_stdout, g_file_stderr;

void libc_init(void) {
    /* Dinkumware ctype bits */
    enum { XD = 0x01, UP = 0x02, SP = 0x04, PU = 0x08, LO = 0x10, DI = 0x20, CN = 0x40, BB = 0x80, XS = 0x100, XA = 0x200 };
    g_ctype_tab = rt_galloc(2 * 257, 4);
    g_tolo_tab = rt_galloc(2 * 257, 4);
    g_toup_tab = rt_galloc(2 * 257, 4);
    for (int ch = 0; ch < 256; ch++) {
        uint16_t f = 0;
        if (ch < 128) {
            if (isxdigit(ch)) f |= XD;
            if (isupper(ch)) f |= UP;
            if (islower(ch)) f |= LO;
            if (isdigit(ch)) f |= DI;
            if (ispunct(ch)) f |= PU;
            if (ch == ' ') f |= SP;
            if (ch == '\t' || ch == '\n' || ch == '\v' || ch == '\f' || ch == '\r') f |= CN;
            else if (iscntrl(ch)) f |= BB;
        }
        rt_w16_g(g_ctype_tab + 2 + 2u * (uint32_t)ch, f);
        rt_w16_g(g_tolo_tab + 2 + 2u * (uint32_t)ch, (uint16_t)((ch < 128) ? tolower(ch) : ch));
        rt_w16_g(g_toup_tab + 2 + 2u * (uint32_t)ch, (uint16_t)((ch < 128) ? toupper(ch) : ch));
    }
    rt_w16_g(g_tolo_tab, 0xffff); rt_w16_g(g_toup_tab, 0xffff);   /* EOF entry */
    uint32_t a;
    if ((a = loader_var_addr(NID__Ctype))) rt_w32_g(a, g_ctype_tab + 2);
    if ((a = loader_var_addr(NID__Tolotab))) rt_w32_g(a, g_tolo_tab + 2);
    if ((a = loader_var_addr(NID__Touptab))) rt_w32_g(a, g_toup_tab + 2);
    /* _FInf / _FNan adalah konstanta float yang dibaca langsung; tanpa diisi nilainya sisa alamat (praktis -0) */
    if ((a = loader_var_addr(NID__FInf))) rt_w32_g(a, 0x7f800000u);
    if ((a = loader_var_addr(NID__FNan))) rt_w32_g(a, 0x7fc00000u);
    RT_LOGI("libc: _FInf=%08x _FNan=%08x", loader_var_addr(NID__FInf) ? rt_r32_g(loader_var_addr(NID__FInf)) : 0u,
            loader_var_addr(NID__FNan) ? rt_r32_g(loader_var_addr(NID__FNan)) : 0u);
    g_file_stdin = loader_var_addr(NID__Stdin);
    g_file_stdout = loader_var_addr(NID__Stdout);
    g_file_stderr = loader_var_addr(NID__Stderr);
    RT_LOGI("libc: ctype %08x stdin %08x stdout %08x stderr %08x", g_ctype_tab, g_file_stdin, g_file_stdout, g_file_stderr);
}

/* ---------------- malloc ---------------- */
static void l_malloc(GuestCtx *c) { RET(gheap_alloc(g_libc_heap, ARG(0), 8)); }
static void l_free(GuestCtx *c) { gheap_free(g_libc_heap, ARG(0)); }
static void l_realloc(GuestCtx *c) { RET(gheap_realloc(g_libc_heap, ARG(0), ARG(1))); }
static void l_memalign(GuestCtx *c) { RET(gheap_alloc(g_libc_heap, ARG(1), ARG(0))); }
/* reallocalign(ptr, size, alignment): realloc that keeps the requested alignment. */
static void l_reallocalign(GuestCtx *c) {
    uint32_t p = ARG(0), size = ARG(1), align = ARG(2);
    if (!p) { RET(gheap_alloc(g_libc_heap, size, align)); return; }
    if (!size) { gheap_free(g_libc_heap, p); RET(0); return; }
    uint32_t old = gheap_usable(g_libc_heap, p);
    if (old >= size && (align <= 8 || !(p & (align - 1)))) { RET(p); return; }
    uint32_t np = gheap_alloc(g_libc_heap, size, align);
    if (np) { memcpy(G2H(np), G2H(p), old < size ? old : size); gheap_free(g_libc_heap, p); }
    RET(np);
}
static void l_calloc(GuestCtx *c) {
    uint32_t n = ARG(0) * ARG(1);
    uint32_t p = gheap_alloc(g_libc_heap, n, 8);
    if (p) memset(G2H(p), 0, n);
    RET(p);
}
static void l_malloc_stats_fast(GuestCtx *c) {
    uint32_t total, used, mf;
    gheap_stats(g_libc_heap, &total, &used, &mf);
    if (ARG(0)) { W32(c, ARG(0), total); W32(c, ARG(0) + 4, total); W32(c, ARG(0) + 8, used); W32(c, ARG(0) + 12, used); }
    RET(0);
}

/* ---------------- string / memory ---------------- */
static void l_memcpy(GuestCtx *c) { if (ARG(2)) memmove(G2H(ARG(0)), G2H(ARG(1)), ARG(2)); RET(ARG(0)); }
static void l_memmove(GuestCtx *c) { if (ARG(2)) memmove(G2H(ARG(0)), G2H(ARG(1)), ARG(2)); RET(ARG(0)); }
static void l_memset(GuestCtx *c) { if (ARG(2)) memset(G2H(ARG(0)), (int)ARG(1), ARG(2)); RET(ARG(0)); }
static void l_memcmp(GuestCtx *c) { RET(ARG(2) ? memcmp(G2H(ARG(0)), G2H(ARG(1)), ARG(2)) : 0); }
static void l_memchr(GuestCtx *c) {
    const uint8_t *p = (const uint8_t *)G2H(ARG(0));
    const void *r = ARG(2) ? memchr(p, (int)(ARG(1) & 0xff), ARG(2)) : NULL;
    RET(r ? ARG(0) + (uint32_t)((const uint8_t *)r - p) : 0);
}
static void l_strlen(GuestCtx *c) { RET(strlen((const char *)G2H(ARG(0)))); }
/* guest wchar_t is 16-bit */
static void l_wcslen(GuestCtx *c) {
    const uint16_t *w = (const uint16_t *)G2H(ARG(0));
    uint32_t n = 0;
    while (w[n]) n++;
    RET(n);
}
static void l_strcpy(GuestCtx *c) { strcpy((char *)G2H(ARG(0)), (const char *)G2H(ARG(1))); RET(ARG(0)); }
static void l_strncpy(GuestCtx *c) { strncpy((char *)G2H(ARG(0)), (const char *)G2H(ARG(1)), ARG(2)); RET(ARG(0)); }
static void l_strcat(GuestCtx *c) { strcat((char *)G2H(ARG(0)), (const char *)G2H(ARG(1))); RET(ARG(0)); }
static void l_strncat(GuestCtx *c) { strncat((char *)G2H(ARG(0)), (const char *)G2H(ARG(1)), ARG(2)); RET(ARG(0)); }
static void l_strcmp(GuestCtx *c) { RET(strcmp((const char *)G2H(ARG(0)), (const char *)G2H(ARG(1)))); }
static void l_strncmp(GuestCtx *c) { RET(strncmp((const char *)G2H(ARG(0)), (const char *)G2H(ARG(1)), ARG(2))); }
static void l_strcoll(GuestCtx *c) { l_strcmp(c); }
static int ncasecmp(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        int x = tolower((unsigned char)a[i]), y = tolower((unsigned char)b[i]);
        if (x != y || !x) return x - y;
    }
    return 0;
}
static void l_strncasecmp(GuestCtx *c) { RET(ncasecmp((const char *)G2H(ARG(0)), (const char *)G2H(ARG(1)), ARG(2))); }
#define GPTR_RESULT(hostres, base_g, base_h) RET((hostres) ? (base_g) + (uint32_t)((const char *)(hostres) - (base_h)) : 0)
static void l_strchr(GuestCtx *c) { const char *s = (const char *)G2H(ARG(0)); GPTR_RESULT(strchr(s, (int)(ARG(1) & 0xff)), ARG(0), s); }
static void l_strrchr(GuestCtx *c) { const char *s = (const char *)G2H(ARG(0)); GPTR_RESULT(strrchr(s, (int)(ARG(1) & 0xff)), ARG(0), s); }
static void l_strstr(GuestCtx *c) { const char *s = (const char *)G2H(ARG(0)); GPTR_RESULT(strstr(s, (const char *)G2H(ARG(1))), ARG(0), s); }
static void l_strpbrk(GuestCtx *c) { const char *s = (const char *)G2H(ARG(0)); GPTR_RESULT(strpbrk(s, (const char *)G2H(ARG(1))), ARG(0), s); }
static void l_strcspn(GuestCtx *c) { RET(strcspn((const char *)G2H(ARG(0)), (const char *)G2H(ARG(1)))); }
static void l_strspn(GuestCtx *c) { RET(strspn((const char *)G2H(ARG(0)), (const char *)G2H(ARG(1)))); }
static __thread uint32_t t_strtok;
static void l_strtok(GuestCtx *c) {
    uint32_t s = ARG(0) ? ARG(0) : t_strtok;
    const char *delim = (const char *)G2H(ARG(1));
    if (!s) { RET(0); return; }
    char *p = (char *)G2H(s);
    p += strspn(p, delim);
    if (!*p) { t_strtok = 0; RET(0); return; }
    char *e = p + strcspn(p, delim);
    uint32_t tok = s + (uint32_t)(p - (char *)G2H(s));
    if (*e) { *e = 0; t_strtok = tok + (uint32_t)(e - p) + 1; } else t_strtok = 0;
    RET(tok);
}
static uint32_t g_strerror_buf;
static void l_strerror(GuestCtx *c) {
    if (!g_strerror_buf) g_strerror_buf = rt_galloc(128, 4);
    snprintf((char *)G2H(g_strerror_buf), 128, "error %d", (int)ARG(0));
    RET(g_strerror_buf);
}
static void l_abs(GuestCtx *c) { int32_t v = (int32_t)ARG(0); RET(v < 0 ? -v : v); }

/* ---------------- conversions ---------------- */
static void l_Stod(GuestCtx *c) {
    /* double _Stod(const char *s, char **endptr, long pten) */
    const char *s = (const char *)G2H(ARG(0)); char *end;
    double v = strtod(s, &end);
    int32_t pten = (int32_t)ARG(2);
    if (pten) v *= pow(10.0, pten);
    if (ARG(1)) W32(c, ARG(1), ARG(0) + (uint32_t)(end - s));
    c->vfp.fd[0] = v;   /* hard-float return in d0 */
}
static void l_Stoul(GuestCtx *c) {
    const char *s = (const char *)G2H(ARG(0)); char *end;
    unsigned long long v = strtoull(s, &end, (int)ARG(2));
    if (v > 0xffffffffull) v = 0xffffffffull;
    if (ARG(1)) W32(c, ARG(1), ARG(0) + (uint32_t)(end - s));
    RET((uint32_t)v);
}
static void l_strtol(GuestCtx *c) {
    const char *s = (const char *)G2H(ARG(0)); char *end;
    long long v = strtoll(s, &end, (int)ARG(2));
    if (v > 0x7fffffffll) v = 0x7fffffffll; if (v < -0x7fffffffll - 1) v = -0x7fffffffll - 1;
    if (ARG(1)) W32(c, ARG(1), ARG(0) + (uint32_t)(end - s));
    RET((int32_t)v);
}
static void l_atoi(GuestCtx *c) { RET(atoi((const char *)G2H(ARG(0)))); }
static void l_atof(GuestCtx *c) { c->vfp.fd[0] = atof((const char *)G2H(ARG(0))); }

/* ---------------- errno ---------------- */
static __thread uint32_t t_errno_addr;
static void l_errno_loc(GuestCtx *c) {
    if (!t_errno_addr) t_errno_addr = rt_galloc(4, 4);
    RET(t_errno_addr);
}

/* ---------------- stdio ---------------- */
typedef struct { uint32_t g; FILE *f; int is_std; } GFile;
#define NGFILE 256
static GFile g_files[NGFILE];
static pthread_mutex_t g_files_lock = PTHREAD_MUTEX_INITIALIZER;

static FILE *gfile(uint32_t g, int *is_console) {
    *is_console = 0;
    if (!g) return NULL;
    if (g == g_file_stdout || g == g_file_stderr) { *is_console = 1; return g == g_file_stdout ? stdout : stderr; }
    if (g == g_file_stdin) return stdin;
    for (int i = 0; i < NGFILE; i++) if (g_files[i].g == g) return g_files[i].f;
    return NULL;
}
static void console_write(const char *s, size_t n) {
    /* game stdout/stderr -> runtime log, line by line */
    static __thread char line[1024]; static __thread size_t ll;
    for (size_t i = 0; i < n; i++) {
        if (s[i] == '\n' || ll == sizeof line - 1) { line[ll] = 0; rt_log(RT_LOG_INFO, "[game] %s", line); ll = 0; }
        if (s[i] != '\n') line[ll++] = s[i];
    }
}
static void l_fopen(GuestCtx *c) {
    const char *path = (const char *)G2H(ARG(0)), *mode = (const char *)G2H(ARG(1));
    char host[1024];
    if (!io_translate(path, host, sizeof host)) { RT_LOGW("fopen(%s): untranslatable path", path); RET(0); return; }
    char m[8]; snprintf(m, sizeof m, "%s", mode);
    if (!strchr(m, 'b') && strlen(m) < 7) strcat(m, "b");
    FILE *f = fopen(host, m);
    RT_LOGI("fopen(%s, %s) -> %s %s", path, mode, host, f ? "ok" : "FAILED");
    if (!f) { RET(0); return; }
    pthread_mutex_lock(&g_files_lock);
    for (int i = 0; i < NGFILE; i++) if (!g_files[i].g) {
        g_files[i].g = rt_galloc(16, 4); g_files[i].f = f;
        pthread_mutex_unlock(&g_files_lock);
        RET(g_files[i].g); return;
    }
    pthread_mutex_unlock(&g_files_lock);
    fclose(f); RET(0);
}
static void l_fclose(GuestCtx *c) {
    uint32_t g = ARG(0);
    pthread_mutex_lock(&g_files_lock);
    for (int i = 0; i < NGFILE; i++) if (g_files[i].g == g) {
        fclose(g_files[i].f); rt_gfree(g); g_files[i].g = 0; g_files[i].f = NULL;
        pthread_mutex_unlock(&g_files_lock); RET(0); return;
    }
    pthread_mutex_unlock(&g_files_lock);
    RET(-1);
}
static void l_freopen(GuestCtx *c) { RT_LOGW("freopen(%s) ignored", G2HS(ARG(0)) ? G2HS(ARG(0)) : "(null)"); RET(ARG(2)); }
static void l_fread(GuestCtx *c) {
    int con; FILE *f = gfile(ARG(3), &con);
    if (!f || con || !ARG(1)) { RET(0); return; }
    RET(fread(G2H(ARG(0)), ARG(1), ARG(2), f));
}
static void l_fwrite(GuestCtx *c) {
    int con; FILE *f = gfile(ARG(3), &con);
    if (con) { console_write((const char *)G2H(ARG(0)), (size_t)ARG(1) * ARG(2)); RET(ARG(2)); return; }
    if (!f || !ARG(1)) { RET(0); return; }
    RET(fwrite(G2H(ARG(0)), ARG(1), ARG(2), f));
}
static void l_fputs(GuestCtx *c) {
    int con; FILE *f = gfile(ARG(1), &con);
    const char *s = (const char *)G2H(ARG(0));
    if (con) { console_write(s, strlen(s)); RET(0); return; }
    RET(f ? fputs(s, f) : -1);
}
static void l_puts(GuestCtx *c) { const char *s = (const char *)G2H(ARG(0)); console_write(s, strlen(s)); console_write("\n", 1); RET(0); }
static void l_fflush(GuestCtx *c) { int con; FILE *f = gfile(ARG(0), &con); if (f && !con) fflush(f); RET(0); }
static void l_ferror(GuestCtx *c) { int con; FILE *f = gfile(ARG(0), &con); RET(f && !con ? ferror(f) : 0); }
static void l_feof(GuestCtx *c) { int con; FILE *f = gfile(ARG(0), &con); RET(f && !con ? feof(f) : 1); }
static void l_getc(GuestCtx *c) { int con; FILE *f = gfile(ARG(0), &con); RET(f && !con ? getc(f) : -1); }
static void l_ungetc(GuestCtx *c) { int con; FILE *f = gfile(ARG(1), &con); RET(f && !con ? ungetc((int)ARG(0), f) : -1); }
static void l_fgets(GuestCtx *c) {
    int con; FILE *f = gfile(ARG(2), &con);
    if (!f || con) { RET(0); return; }
    RET(fgets((char *)G2H(ARG(0)), (int)ARG(1), f) ? ARG(0) : 0);
}
static void l_fseek(GuestCtx *c) { int con; FILE *f = gfile(ARG(0), &con); RET(f && !con ? fseek(f, (long)(int32_t)ARG(1), (int)ARG(2)) : -1); }
static void l_ftell(GuestCtx *c) { int con; FILE *f = gfile(ARG(0), &con); RET(f && !con ? (uint32_t)ftell(f) : (uint32_t)-1); }

/* printf family */
static void out_fmt_console(GuestCtx *c, uint32_t fmt, GuestVa va) {
    size_t n; char *s = gfmt_format(c, (const char *)G2H(fmt), &va, &n);
    console_write(s, n); free(s); RET(n);
}
static void l_printf(GuestCtx *c) { out_fmt_console(c, ARG(0), gva_regs(c, 1)); }
static void l_vprintf(GuestCtx *c) { out_fmt_console(c, ARG(0), gva_list(c, ARG(1))); }
static void fprintf_common(GuestCtx *c, uint32_t fp, uint32_t fmt, GuestVa va) {
    int con; FILE *f = gfile(fp, &con);
    size_t n; char *s = gfmt_format(c, (const char *)G2H(fmt), &va, &n);
    if (con) console_write(s, n); else if (f) fwrite(s, 1, n, f);
    free(s); RET(n);
}
static void l_fprintf(GuestCtx *c) { fprintf_common(c, ARG(0), ARG(1), gva_regs(c, 2)); }
static void l_vfprintf(GuestCtx *c) { fprintf_common(c, ARG(0), ARG(1), gva_list(c, ARG(2))); }
static void sprintf_common(GuestCtx *c, uint32_t dst, uint32_t size, int bounded, uint32_t fmt, GuestVa va) {
    size_t n; char *s = gfmt_format(c, (const char *)G2H(fmt), &va, &n);
    if (!bounded) memcpy(G2H(dst), s, n + 1);
    else if (size) { size_t k = n < size - 1 ? n : size - 1; memcpy(G2H(dst), s, k); W8(c, dst + k, 0); }
    free(s); RET(n);
}
static void l_sprintf(GuestCtx *c) { sprintf_common(c, ARG(0), 0, 0, ARG(1), gva_regs(c, 2)); }
static void l_vsprintf(GuestCtx *c) { sprintf_common(c, ARG(0), 0, 0, ARG(1), gva_list(c, ARG(2))); }
static void l_snprintf(GuestCtx *c) { sprintf_common(c, ARG(0), ARG(1), 1, ARG(2), gva_regs(c, 3)); }
static void l_vsnprintf(GuestCtx *c) { sprintf_common(c, ARG(0), ARG(1), 1, ARG(2), gva_list(c, ARG(3))); }
static void l_sscanf(GuestCtx *c) {
    GuestVa va = gva_regs(c, 2);
    RET(gfmt_scan(c, (const char *)G2H(ARG(0)), (const char *)G2H(ARG(1)), &va));
}
static void l_vsscanf(GuestCtx *c) {
    GuestVa va = gva_list(c, ARG(2));
    RET(gfmt_scan(c, (const char *)G2H(ARG(0)), (const char *)G2H(ARG(1)), &va));
}

/* ---------------- stdlib misc ---------------- */
static uint32_t g_rand_next = 1;
static void l_srand(GuestCtx *c) { g_rand_next = ARG(0); }
static void l_rand(GuestCtx *c) { g_rand_next = g_rand_next * 1103515245u + 12345u; RET((g_rand_next >> 16) & 0x7fff); }
static void l_clock(GuestCtx *c) { RET((uint32_t)rt_time_us()); }
static void l_time(GuestCtx *c) { uint32_t t = (uint32_t)time(NULL); if (ARG(0)) W32(c, ARG(0), t); RET(t); }
static void l_abort(GuestCtx *c) { rt_fatal("guest abort() (lr=%08x)", c->r[14]); }
void kthread_exit_current(int32_t status);
static void l_exit(GuestCtx *c) {
    RT_LOGI("guest exit(%d) lr=%08x", (int)ARG(0), c->r[14]);
    if (ARG(0)) rt_dump_context("guest exit with nonzero status");
    rt_process_exit((int)ARG(0));
    kthread_exit_current((int32_t)ARG(0));
}
static void l_atexit(GuestCtx *c) { RET(0); }
static void l_nop(GuestCtx *c) { (void)c; }

/* qsort / bsearch with guest comparator */
static void gswap(uint8_t *a, uint8_t *b, uint32_t n) { while (n--) { uint8_t t = *a; *a++ = *b; *b++ = t; } }
static int gcmp(GuestCtx *c, uint32_t fn, uint32_t a, uint32_t b) { return (int32_t)rt_call_guest(c, fn, 2, a, b); }
static void gqsort(GuestCtx *c, uint32_t base, uint32_t n, uint32_t sz, uint32_t fn) {
    while (n > 1) {
        if (n < 8) {   /* insertion sort */
            for (uint32_t i = 1; i < n; i++)
                for (uint32_t j = i; j > 0 && gcmp(c, fn, base + (j - 1) * sz, base + j * sz) > 0; j--)
                    gswap(g_mem + base + (j - 1) * sz, g_mem + base + j * sz, sz);
            return;
        }
        uint32_t mid = n / 2;
        uint32_t lo = 0, hi = n - 1;
        /* median of three into position hi */
        if (gcmp(c, fn, base + lo * sz, base + mid * sz) > 0) gswap(g_mem + base + lo * sz, g_mem + base + mid * sz, sz);
        if (gcmp(c, fn, base + mid * sz, base + hi * sz) > 0) gswap(g_mem + base + mid * sz, g_mem + base + hi * sz, sz);
        if (gcmp(c, fn, base + lo * sz, base + mid * sz) > 0) gswap(g_mem + base + lo * sz, g_mem + base + mid * sz, sz);
        gswap(g_mem + base + mid * sz, g_mem + base + hi * sz, sz);   /* pivot at hi */
        uint32_t store = 0;
        for (uint32_t i = 0; i < hi; i++)
            if (gcmp(c, fn, base + i * sz, base + hi * sz) < 0) { if (i != store) gswap(g_mem + base + i * sz, g_mem + base + store * sz, sz); store++; }
        gswap(g_mem + base + store * sz, g_mem + base + hi * sz, sz);
        /* recurse into smaller half, loop on larger */
        uint32_t left = store, right = n - store - 1;
        if (left < right) { gqsort(c, base, left, sz, fn); base += (store + 1) * sz; n = right; }
        else { gqsort(c, base + (store + 1) * sz, right, sz, fn); n = left; }
    }
}
static void l_qsort(GuestCtx *c) { gqsort(c, ARG(0), ARG(1), ARG(2), ARG(3)); }
static void l_bsearch(GuestCtx *c) {
    uint32_t key = ARG(0), base = ARG(1), n = ARG(2), sz = ARG(3), fn = ARG(4);
    uint32_t lo = 0, hi = n;
    while (lo < hi) {
        uint32_t m = (lo + hi) / 2;
        int r = gcmp(c, fn, key, base + m * sz);
        if (r == 0) { RET(base + m * sz); return; }
        if (r < 0) hi = m; else lo = m + 1;
    }
    RET(0);
}

/* ---------------- C++ runtime bits ---------------- */
static pthread_mutex_t g_guard_lock;
static pthread_once_t g_guard_once = PTHREAD_ONCE_INIT;
static void guard_init(void) {
    pthread_mutexattr_t a; pthread_mutexattr_init(&a);
    pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&g_guard_lock, &a);
}
static void l_guard_acquire(GuestCtx *c) {
    pthread_once(&g_guard_once, guard_init);
    if (R8(c, ARG(0)) & 1) { RET(0); return; }
    pthread_mutex_lock(&g_guard_lock);
    if (R8(c, ARG(0)) & 1) { pthread_mutex_unlock(&g_guard_lock); RET(0); return; }
    RET(1);   /* caller runs the initializer, then __cxa_guard_release */
}
static void l_guard_release(GuestCtx *c) { W8(c, ARG(0), 1); pthread_mutex_unlock(&g_guard_lock); }
static void l_guard_abort(GuestCtx *c) { pthread_mutex_unlock(&g_guard_lock); }

static void l_exception_ctor(GuestCtx *c) { RET(ARG(0)); /* ponytail: vptr left as set by caller */ }
static void l_exception_raise(GuestCtx *c) { rt_fatal("C++ exception raised (std::exception::_Raise, this=%08x lr=%08x)", ARG(0), c->r[14]); }
static void l_xran(GuestCtx *c) { rt_fatal("std::string out_of_range (_Xran) lr=%08x", c->r[14]); }
static void l_xlen(GuestCtx *c) { rt_fatal("std::string length_error (_Xlen) lr=%08x", c->r[14]); }
static void l_dtor_this(GuestCtx *c) { RET(ARG(0)); }
static void l_div0(GuestCtx *c) { RT_LOGW("integer division by zero (lr=%08x)", c->r[14]); RET(0); }

/* ---------------- setjmp / longjmp ---------------- */
typedef struct { uint32_t gbuf; KThread *thr; intptr_t hb[RT_SJ_WORDS]; uint32_t r[16]; uint64_t d[8]; uint32_t fpscr; int has_host; } JmpSlot;
/* Lua's pcall does setjmp per protected call and almost never longjmps, so slots must be reclaimed:
 * a slot whose saved SP is below the current SP (same stack, within 4MB) belongs to a frame that has
 * already returned -> free it. Fibers run on other guest stacks, so the 4MB window keeps their slots. */
#define NJMP 4096
static JmpSlot g_jmp[NJMP];
static pthread_mutex_t g_jmp_lock = PTHREAD_MUTEX_INITIALIZER;
static int stale(const JmpSlot *s, KThread *t, uint32_t sp) {
    return s->gbuf && s->thr == t && s->r[13] < sp && sp - s->r[13] < (4u << 20);
}
static JmpSlot *jmp_find(uint32_t gbuf, int create, uint32_t sp) {
    KThread *t = kthread_self();
    JmpSlot *freeslot = NULL, *found = NULL;
    pthread_mutex_lock(&g_jmp_lock);
    for (int i = 0; i < NJMP; i++) {
        JmpSlot *s = &g_jmp[i];
        if (s->gbuf == gbuf && s->thr == t) { found = s; continue; }
        if (create && stale(s, t, sp)) s->gbuf = 0;
        if (!s->gbuf && !freeslot) freeslot = s;
    }
    if (!found && create && freeslot) { freeslot->gbuf = gbuf; freeslot->thr = t; found = freeslot; }
    pthread_mutex_unlock(&g_jmp_lock);
    return found;
}
static JmpSlot *jmp_save(GuestCtx *c) {
    JmpSlot *s = jmp_find(c->r[0], 1, c->r[13]);
    if (!s) rt_fatal("setjmp: jmp_buf table full (%d live slots)", NJMP);
    memcpy(s->r, c->r, sizeof s->r);
    memcpy(s->d, &c->vfp.d[8], sizeof s->d);
    s->fpscr = c->fpscr;
    W32(c, c->r[0], 0x4A4D5042u /* 'BPMJ' */);
    return s;
}
intptr_t *rt_setjmp_slot(GuestCtx *c) { JmpSlot *s = jmp_save(c); s->has_host = 1; return s->hb; }
static void l_setjmp(GuestCtx *c) { JmpSlot *s = jmp_save(c); s->has_host = 0; RET(0); }
static void l_longjmp(GuestCtx *c) {
    uint32_t gbuf = ARG(0), val = ARG(1) ? ARG(1) : 1;
    JmpSlot *s = jmp_find(gbuf, 0, 0);
    if (!s || !s->has_host) rt_fatal("longjmp(%08x): no host context (recompiler must emit RT_GUEST_SETJMP for setjmp calls)", gbuf);
    memcpy(c->r, s->r, sizeof s->r);
    memcpy(&c->vfp.d[8], s->d, sizeof s->d);
    c->fpscr = s->fpscr;
    c->r[0] = val;
    RT_SJ_LONG(s->hb);
}

/* ---------------- libm (softfp) ---------------- */
/* Vita imports use the hard-float AAPCS-VFP ABI: FP args in s0/s1 or d0/d1, FP results in s0/d0
 * (integer/pointer args still in r0..r3). Verified from the generated call sites (recompiler agent). */
#define D0 (c->vfp.fd[0])
#define D1 (c->vfp.fd[1])
#define F0 (c->vfp.f[0])
#define F1 (c->vfp.f[1])
#define RETD(x) do { c->vfp.fd[0] = (x); } while (0)
#define RETF(x) do { c->vfp.f[0] = (x); } while (0)
#define MD1(nm, fn) static void m_##nm(GuestCtx *c) { RETD(fn(D0)); }
#define MD2(nm, fn) static void m_##nm(GuestCtx *c) { RETD(fn(D0, D1)); }
#define MF1(nm, fn) static void m_##nm(GuestCtx *c) { RETF(fn(F0)); }
#define MF2(nm, fn) static void m_##nm(GuestCtx *c) { RETF(fn(F0, F1)); }
MD1(floor, floor) MD1(ceil, ceil) MD1(tanh, tanh) MD1(asin, asin) MD1(acos, acos) MD1(atan, atan) MD1(tan, tan)
MD1(sqrt, sqrt) MD1(exp, exp) MD1(fabs, fabs) MD1(sin, sin) MD1(cos, cos) MD1(log, log) MD1(log10, log10)
MD2(pow, pow) MD2(fmod, fmod) MD2(atan2, atan2)
MF1(acosf, acosf) MF1(asinf, asinf) MF1(expf, expf) MF1(ceilf, ceilf) MF1(fabsf, fabsf) MF1(tanf, tanf)
MF1(sqrtf, sqrtf) MF1(floorf, floorf) MF1(sinf, sinf) MF1(cosf, cosf) MF1(logf, logf)
MF2(atan2f, atan2f) MF2(powf, powf) MF2(fmodf, fmodf)
static void m_ldexp(GuestCtx *c) { RETD(ldexp(D0, (int)ARG(0))); }
static void m_frexp(GuestCtx *c) { int e; double r = frexp(D0, &e); if (ARG(0)) W32(c, ARG(0), (uint32_t)e); RETD(r); }
static void m_modf(GuestCtx *c) { double ip; double r = modf(D0, &ip); if (ARG(0)) W64(c, ARG(0), rt_d2u(ip)); RETD(r); }
static double dsin_q(double x, uint32_t q) {
    switch (q & 3) { case 0: return sin(x); case 1: return cos(x); case 2: return -sin(x); default: return -cos(x); }
}
static void m_Sin(GuestCtx *c) { RETD(dsin_q(D0, ARG(2))); }
static void m_FSin(GuestCtx *c) { RETF((float)dsin_q(F0, ARG(1))); }
static double dlog_b(double x, int32_t b) { return b == 0 ? log(x) : b > 0 ? log10(x) : log2(x); }
static void m_Log(GuestCtx *c) { RETD(dlog_b(D0, (int32_t)ARG(2))); }
static void m_FLog(GuestCtx *c) { RETF((float)dlog_b(F0, (int32_t)ARG(1))); }
static void m_Sinh(GuestCtx *c) { RETD(D1 * sinh(D0)); }
static void m_Cosh(GuestCtx *c) { RETD(D1 * cosh(D0)); }

/* ---------------- sceClib (SceLibKernel) ---------------- */
typedef struct { uint32_t base; GHeap *h; } Mspace;
static Mspace g_msp[32];
static GHeap *msp_get(uint32_t m) { for (int i = 0; i < 32; i++) if (g_msp[i].base == m && m) return g_msp[i].h; return NULL; }
static void cl_MspaceCreate(GuestCtx *c) {
    uint32_t base = ARG(0), cap = ARG(1);
    for (int i = 0; i < 32; i++) if (!g_msp[i].base) {
        g_msp[i].base = base; g_msp[i].h = gheap_create(base, cap, "mspace");
        RT_LOGI("sceClibMspaceCreate(%08x, %x)", base, cap);
        RET(base); return;
    }
    RET(0);
}
static void cl_MspaceDestroy(GuestCtx *c) {
    for (int i = 0; i < 32; i++) if (g_msp[i].base == ARG(0)) { gheap_destroy(g_msp[i].h); g_msp[i].base = 0; g_msp[i].h = NULL; }
    RET(0);
}
static void cl_MspaceMalloc(GuestCtx *c) { RET(gheap_alloc(msp_get(ARG(0)), ARG(1), 8)); }
static void cl_MspaceMemalign(GuestCtx *c) { RET(gheap_alloc(msp_get(ARG(0)), ARG(2), ARG(1))); }
static void cl_MspaceFree(GuestCtx *c) { gheap_free(msp_get(ARG(0)), ARG(1)); }
static void cl_MspaceRealloc(GuestCtx *c) { RET(gheap_realloc(msp_get(ARG(0)), ARG(1), ARG(2))); }
static void cl_MspaceCalloc(GuestCtx *c) {
    uint32_t n = ARG(1) * ARG(2), p = gheap_alloc(msp_get(ARG(0)), n, 8);
    if (p) memset(G2H(p), 0, n);
    RET(p);
}
static void cl_Printf(GuestCtx *c) { out_fmt_console(c, ARG(0), gva_regs(c, 1)); }
static void cl_Vprintf(GuestCtx *c) { out_fmt_console(c, ARG(0), gva_list(c, ARG(1))); }
static void cl_Snprintf(GuestCtx *c) { sprintf_common(c, ARG(0), ARG(1), 1, ARG(2), gva_regs(c, 3)); }
static void cl_Vsnprintf(GuestCtx *c) { sprintf_common(c, ARG(0), ARG(1), 1, ARG(2), gva_list(c, ARG(3))); }

/* ---------------- C++ runtime: new/delete, std::_Mutex ---------------- */
static void l_new(GuestCtx *c) { RET(gheap_alloc(g_libc_heap, ARG(0), 8)); }

/* one recursive host mutex per guest std::_Mutex object */
#define NSTDMTX 512
static struct { uint32_t obj; int ready; pthread_mutex_t m; } g_stdmtx[NSTDMTX];
static pthread_mutex_t g_stdmtx_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t *stdmtx_get(uint32_t obj) {
    pthread_mutex_t *r = NULL;
    int free_i = -1;
    pthread_mutex_lock(&g_stdmtx_lock);
    for (int i = 0; i < NSTDMTX; i++) {
        if (g_stdmtx[i].obj == obj) { r = &g_stdmtx[i].m; break; }
        if (!g_stdmtx[i].obj && free_i < 0) free_i = i;
    }
    if (!r && free_i >= 0) {
        if (!g_stdmtx[free_i].ready) {
            pthread_mutexattr_t a;
            pthread_mutexattr_init(&a);
            pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
            pthread_mutex_init(&g_stdmtx[free_i].m, &a);
            pthread_mutexattr_destroy(&a);
            g_stdmtx[free_i].ready = 1;
        }
        g_stdmtx[free_i].obj = obj;
        r = &g_stdmtx[free_i].m;
    }
    pthread_mutex_unlock(&g_stdmtx_lock);
    if (!r) rt_fatal("std::_Mutex table full");
    return r;
}
static void l_mtx_lock(GuestCtx *c) { pthread_mutex_lock(stdmtx_get(ARG(0))); RET(ARG(0)); }
static void l_mtx_unlock(GuestCtx *c) { pthread_mutex_unlock(stdmtx_get(ARG(0))); RET(ARG(0)); }
static void l_mtx_dtor(GuestCtx *c) {
    pthread_mutex_lock(&g_stdmtx_lock);
    for (int i = 0; i < NSTDMTX; i++) if (g_stdmtx[i].obj == ARG(0)) g_stdmtx[i].obj = 0;
    pthread_mutex_unlock(&g_stdmtx_lock);
    RET(ARG(0));
}

/* ---------------- extra string / wide string (16-bit wchar_t) ---------------- */
#define WSTR(a) ((uint16_t *)G2H(a))
static uint32_t wlen16(const uint16_t *w) { uint32_t n = 0; while (w[n]) n++; return n; }
/* _Sinx(x, qoff): Dinkumware sine/cosine core; x in d0, quadrant in r0. */
static void l_Sinx(GuestCtx *c) {
    double x = c->vfp.fd[0];
    switch (ARG(0) & 3u) { case 0: x = sin(x); break; case 1: x = cos(x); break; case 2: x = -sin(x); break; default: x = -cos(x); }
    c->vfp.fd[0] = x;
}
/* llabs: 64-bit argument and result in r0:r1. */
static void l_llabs(GuestCtx *c) { uint64_t v = ARG64(0); if ((int64_t)v < 0) v = 0 - v; RET64(v); }
/* mbstowcs / wcstombs: "C" locale, one byte <-> one 16-bit unit. */
static void l_mbstowcs(GuestCtx *c) {
    uint32_t dst = ARG(0), n = ARG(2), i = 0;
    const uint8_t *s = (const uint8_t *)G2H(ARG(1));
    if (!dst) { RET(strlen((const char *)s)); return; }
    uint16_t *d = WSTR(dst);
    for (; i < n; i++) { d[i] = s[i]; if (!s[i]) break; }
    RET(i);
}
static void l_wcstombs(GuestCtx *c) {
    uint32_t dst = ARG(0), n = ARG(2), i = 0;
    const uint16_t *s = WSTR(ARG(1));
    uint8_t *d = dst ? (uint8_t *)G2H(dst) : NULL;
    for (; !d || i < n; i++) {
        if (s[i] > 0xff) { RET(-1); return; }   /* not representable */
        if (d) d[i] = (uint8_t)s[i];
        if (!s[i]) break;
    }
    RET(i);
}
static void l_wcscpy(GuestCtx *c) { memmove(WSTR(ARG(0)), WSTR(ARG(1)), (wlen16(WSTR(ARG(1))) + 1) * 2); RET(ARG(0)); }
static void l_wcsncpy(GuestCtx *c) {
    uint16_t *d = WSTR(ARG(0)); const uint16_t *s = WSTR(ARG(1));
    uint32_t i = 0, n = ARG(2);
    for (; i < n && s[i]; i++) d[i] = s[i];
    for (; i < n; i++) d[i] = 0;
    RET(ARG(0));
}
static void l_wcscmp(GuestCtx *c) {
    const uint16_t *a = WSTR(ARG(0)), *b = WSTR(ARG(1));
    while (*a && *a == *b) a++, b++;
    RET((int)*a - (int)*b);
}
static void l_wcschr(GuestCtx *c) {
    const uint16_t *s = WSTR(ARG(0)); uint16_t ch = (uint16_t)ARG(1);
    for (uint32_t i = 0;; i++) {
        if (s[i] == ch) { RET(ARG(0) + i * 2); return; }
        if (!s[i]) break;
    }
    RET(0);
}
static void l_wcsstr(GuestCtx *c) {
    const uint16_t *s = WSTR(ARG(0)), *t = WSTR(ARG(1));
    uint32_t n = wlen16(t), m = wlen16(s);
    for (uint32_t i = 0; i + n <= m; i++)
        if (!memcmp(s + i, t, n * 2)) { RET(ARG(0) + i * 2); return; }
    RET(0);
}
static void l_wmemmove(GuestCtx *c) { if (ARG(2)) memmove(WSTR(ARG(0)), WSTR(ARG(1)), (size_t)ARG(2) * 2); RET(ARG(0)); }
static void l_strcasecmp(GuestCtx *c) { RET(ncasecmp((const char *)G2H(ARG(0)), (const char *)G2H(ARG(1)), (size_t)-1)); }
static void l_strdup(GuestCtx *c) {
    uint32_t n = (uint32_t)strlen((const char *)G2H(ARG(0))) + 1;
    uint32_t p = gheap_alloc(g_libc_heap, n, 8);
    if (p) memcpy(G2H(p), G2H(ARG(0)), n);
    RET(p);
}
MF1(truncf, truncf) MF1(tanhf, tanhf) MF1(atanf, atanf)
static void m_ldexpf(GuestCtx *c) { RETF(ldexpf(F0, (int)ARG(0))); }
/* ---------------- extra SceLibc / SceLibm / SceLibstdcxx (MotoGP 14) ---------------- */
static void x_nop(GuestCtx *c) { RET(0); }
static void x_this(GuestCtx *c) { (void)c; }                  /* returns r0 = this / unchanged */
static void x_throw(GuestCtx *c) { rt_fatal("C++ exception thrown by game (lr=%08x)", c->r[14]); }
static void x_mbtowc(GuestCtx *c) {
    if (!ARG(1) || !ARG(2)) { RET(0); return; }
    uint8_t ch = R8(c, ARG(1));
    if (ARG(0)) W16(c, ARG(0), ch);
    RET(ch ? 1 : 0);
}
static void x_wctomb(GuestCtx *c) {
    if (!ARG(0)) { RET(0); return; }
    uint32_t wc = ARG(1) & 0xffff;
    if (wc > 0xff) { RET(-1); return; }
    W8(c, ARG(0), wc); RET(1);
}
static uint64_t x_strint(GuestCtx *c, int sign, int bits, int *err) {
    const char *s = (const char *)G2H(ARG(0)); char *end;
    int saved = errno; errno = 0;
    uint64_t v;
    if (sign) {
        long long x = strtoll(s, &end, (int)ARG(2));
        if (bits == 32 && x > INT32_MAX) { x = INT32_MAX; errno = ERANGE; }
        if (bits == 32 && x < INT32_MIN) { x = INT32_MIN; errno = ERANGE; }
        v = (uint64_t)x;
    } else {
        v = strtoull(s, &end, (int)ARG(2));
        if (bits == 32 && v > UINT32_MAX) { v = UINT32_MAX; errno = ERANGE; }
    }
    *err = errno == ERANGE ? ERANGE : 0; errno = saved;
    if (ARG(1)) W32(c, ARG(1), ARG(0) + (uint32_t)(end - s));
    return v;
}
#define XINT(nm, sign, bits, haserr) static void x_##nm(GuestCtx *c) { \
    int e; uint32_t pe = haserr ? ARG(3) : 0; uint64_t v = x_strint(c, sign, bits, &e); \
    if (pe) W32(c, pe, e); if (bits == 64) RET64(v); else RET((uint32_t)v); }
XINT(Stoll, 1, 64, 0) XINT(Stoull, 0, 64, 0) XINT(Stollx, 1, 64, 1) XINT(Stoullx, 0, 64, 1)
XINT(Stolx, 1, 32, 1) XINT(Stoulx, 0, 32, 1)
static double x_strdbl(GuestCtx *c) {
    const char *s = (const char *)G2H(ARG(0)); char *end;
    double v = strtod(s, &end);
    if ((int32_t)ARG(2)) v *= pow(10.0, (int32_t)ARG(2));
    if (ARG(1)) W32(c, ARG(1), ARG(0) + (uint32_t)(end - s));
    if (ARG(3)) W32(c, ARG(3), 0);
    return v;
}
static void x_Stofx(GuestCtx *c) { float v = (float)x_strdbl(c); c->vfp.f[0] = v; }
static void x_Stodx(GuestCtx *c) { double v = x_strdbl(c); c->vfp.fd[0] = v; }

static uint32_t x_tm(GuestCtx *c, const time_t *t) {
    static uint32_t g; if (!g) g = rt_galloc(44, 4);
    struct tm tmv = *localtime(t);
    int32_t *o = (int32_t *)G2H(g);
    o[0] = tmv.tm_sec; o[1] = tmv.tm_min; o[2] = tmv.tm_hour; o[3] = tmv.tm_mday; o[4] = tmv.tm_mon;
    o[5] = tmv.tm_year; o[6] = tmv.tm_wday; o[7] = tmv.tm_yday; o[8] = tmv.tm_isdst;
    return g;
}
static void x_localtime(GuestCtx *c) { time_t t = ARG(0) ? (time_t)R32(c, ARG(0)) : 0; RET(x_tm(c, &t)); }
static void x_ctime(GuestCtx *c) {
    static uint32_t g; if (!g) g = rt_galloc(64, 4);
    time_t t = ARG(0) ? (time_t)R32(c, ARG(0)) : 0;
    strftime((char *)G2H(g), 64, "%a %b %e %H:%M:%S %Y\n", localtime(&t));
    RET(g);
}
static void x_difftime(GuestCtx *c) { c->vfp.fd[0] = (double)(int32_t)ARG(0) - (double)(int32_t)ARG(1); }
static void x_div(GuestCtx *c) {                              /* div_t returned through r0 */
    int32_t n = (int32_t)ARG(1), d = (int32_t)ARG(2);
    int32_t q = d && !(n == INT32_MIN && d == -1) ? n / d : 0;
    int32_t r = d && !(n == INT32_MIN && d == -1) ? n % d : 0;
    W32(c, ARG(0), q); W32(c, ARG(0) + 4, r);
}
static void x_perror(GuestCtx *c) { RT_LOGW("[game] perror: %s", ARG(0) ? G2HS(ARG(0)) : ""); }
static void x_fgetc(GuestCtx *c) { l_getc(c); }
static void x_fputc(GuestCtx *c) {
    int con; FILE *f = gfile(ARG(1), &con); char ch = (char)ARG(0);
    if (con) { console_write(&ch, 1); RET((uint8_t)ch); return; }
    RET(f ? fputc((uint8_t)ch, f) : -1);
}
static void x_fgetpos(GuestCtx *c) {
    int con; FILE *f = gfile(ARG(0), &con); long p = f && !con ? ftell(f) : -1;
    if (p < 0) { RET(-1); return; }
    W64(c, ARG(1), (uint64_t)p); RET(0);
}
static void x_fsetpos(GuestCtx *c) {
    int con; FILE *f = gfile(ARG(0), &con);
    RET(f && !con ? fseek(f, (long)R64(c, ARG(1)), SEEK_SET) : -1);
}
/* std::_Fiopen(name, openmode, prot) -> FILE*; in=1 out=2 ate=4 app=8 trunc=0x10 binary=0x20 */
static void x_Fiopen(GuestCtx *c) {
    uint32_t m = ARG(1);
    const char *mode = (m & 8) ? ((m & 1) ? "a+b" : "ab")
                     : (m & 2) ? ((m & 0x10) ? ((m & 1) ? "w+b" : "wb") : ((m & 1) ? "r+b" : "wb"))
                     : "rb";
    static uint32_t gmode; if (!gmode) gmode = rt_galloc(8 * 8, 4);
    uint32_t slot = gmode + 8u * (m & 7);
    snprintf((char *)G2H(slot), 8, "%s", mode);
    c->r[1] = slot;
    l_fopen(c);
    if (c->r[0] && (m & 4)) { int con; FILE *f = gfile(c->r[0], &con); if (f) fseek(f, 0, SEEK_END); }
}
/* wide printf/scanf: narrow the format, format, widen the result */
static char *x_narrow(GuestCtx *c, uint32_t w) {
    uint32_t n = w ? wlen16(WSTR(w)) : 0;
    char *s = (char *)malloc(n + 1);
    for (uint32_t i = 0; i < n; i++) { uint16_t u = WSTR(w)[i]; s[i] = u > 0xff ? '?' : (char)u; }
    s[n] = 0; return s;
}
static void x_wprint(GuestCtx *c, GuestVa va) {
    uint32_t dst = ARG(0), size = ARG(1);
    char *fmt = x_narrow(c, ARG(2));
    size_t n; char *s = gfmt_format(c, fmt, &va, &n);
    if (size) {
        size_t k = n < size - 1 ? n : size - 1;
        for (size_t i = 0; i < k; i++) WSTR(dst)[i] = (uint8_t)s[i];
        WSTR(dst)[k] = 0;
    }
    RET(n < size ? (uint32_t)n : (uint32_t)-1);
    free(s); free(fmt);
}
static void x_swprintf(GuestCtx *c) { x_wprint(c, gva_regs(c, 3)); }
static void x_vswprintf(GuestCtx *c) { x_wprint(c, gva_list(c, ARG(3))); }
static void x_swscanf(GuestCtx *c) {
    char *s = x_narrow(c, ARG(0)), *fmt = x_narrow(c, ARG(1));
    GuestVa va = gva_regs(c, 2);
    RET(gfmt_scan(c, s, fmt, &va));
    free(s); free(fmt);
}
/* Dinkumware: _FDtest(float*) -> 0 zero, -1 finite, -2 denormal, 1 inf, 2 NaN */
static void x_FDtest(GuestCtx *c) {
    float v = rt_u2f(R32(c, ARG(0)));
    switch (fpclassify(v)) { case FP_ZERO: RET(0); break; case FP_INFINITE: RET(1); break;
        case FP_NAN: RET(2); break; case FP_SUBNORMAL: RET(-2); break; default: RET(-1); }
}
static void x_FSinx(GuestCtx *c) {
    float x = c->vfp.f[0];
    switch (ARG(0) & 3u) { case 0: x = sinf(x); break; case 1: x = cosf(x); break; case 2: x = -sinf(x); break; default: x = -cosf(x); }
    c->vfp.f[0] = x;
}
static void x_ldexpl(GuestCtx *c) { c->vfp.fd[0] = ldexp(c->vfp.fd[0], (int)ARG(0)); }
/* std::setw(n): returns _Smanip<int>{ fn, arg } through r0; fn only sets width, a no-op here */
static void x_setw(GuestCtx *c) {
    static uint32_t fn; if (!fn) fn = rt_make_thunk(x_this, "setw_apply");
    W32(c, ARG(0), fn); W32(c, ARG(0) + 4, ARG(1));
}

const RtExport rt_exports_core_libc[] = {
    E(malloc, l_malloc), E(free, l_free), E(realloc, l_realloc), E(memalign, l_memalign), E(calloc, l_calloc),
    E(reallocalign, l_reallocalign), E(wcslen, l_wcslen),
    E(_ZNSt8ios_base4InitC1Ev, l_dtor_this), E(_ZNSt6_WinitC1Ev, l_dtor_this),
    E(malloc_stats_fast, l_malloc_stats_fast),
    E(memcpy, l_memcpy), E(memmove, l_memmove), E(memset, l_memset), E(memcmp, l_memcmp), E(memchr, l_memchr),
    E(strlen, l_strlen), E(strcpy, l_strcpy), E(strncpy, l_strncpy), E(strcat, l_strcat), E(strncat, l_strncat),
    E(strcmp, l_strcmp), E(strncmp, l_strncmp), E(strcoll, l_strcoll), E(strchr, l_strchr), E(strrchr, l_strrchr),
    E(strstr, l_strstr), E(strpbrk, l_strpbrk), E(strcspn, l_strcspn), E(strspn, l_strspn), E(strtok, l_strtok),
    E(strerror, l_strerror), E(abs, l_abs), E(strtol, l_strtol), E(atoi, l_atoi), E(atof, l_atof),
    E(_Stod, l_Stod), E(_Stoul, l_Stoul), E(_sceLibcErrnoLoc, l_errno_loc),
    E(fopen, l_fopen), E(fclose, l_fclose), E(freopen, l_freopen), E(fread, l_fread), E(fwrite, l_fwrite),
    E(fputs, l_fputs), E(puts, l_puts), E(fflush, l_fflush), E(ferror, l_ferror), E(feof, l_feof), E(getc, l_getc),
    E(ungetc, l_ungetc), E(fgets, l_fgets), E(fseek, l_fseek), E(ftell, l_ftell),
    E(printf, l_printf), E(vprintf, l_vprintf), E(fprintf, l_fprintf), E(vfprintf, l_vfprintf),
    E(sprintf, l_sprintf), E(vsprintf, l_vsprintf), E(snprintf, l_snprintf), E(vsnprintf, l_vsnprintf),
    E(sscanf, l_sscanf), E(vsscanf, l_vsscanf),
    E(srand, l_srand), E(rand, l_rand), E(clock, l_clock), E(time, l_time), E(abort, l_abort), E(exit, l_exit),
    E(__cxa_atexit, l_atexit), E(__aeabi_atexit, l_atexit), E(__cxa_set_dso_handle_main, l_nop),
    E(qsort, l_qsort), E(bsearch, l_bsearch),
    E(__cxa_guard_acquire, l_guard_acquire), E(__cxa_guard_release, l_guard_release), E(__cxa_guard_abort, l_guard_abort),
    E(_ZNSt9exceptionC2Ev, l_exception_ctor), E(_ZNKSt9exception6_RaiseEv, l_exception_raise),
    E(_ZNKSt12_String_base5_XranEv, l_xran), E(_ZNKSt12_String_base5_XlenEv, l_xlen),
    E(_ZNSt12out_of_rangeD1Ev, l_dtor_this), E(_ZNSt12length_errorD1Ev, l_dtor_this),
    E(__sce_aeabi_idiv0, l_div0), E(__sce_aeabi_ldiv0, l_div0),
    E(setjmp, l_setjmp), E(longjmp, l_longjmp),
    /* libm */
    E(floor, m_floor), E(ceil, m_ceil), E(tanh, m_tanh), E(asin, m_asin), E(acos, m_acos), E(atan, m_atan), E(tan, m_tan),
    E(sqrt, m_sqrt), E(exp, m_exp), E(fabs, m_fabs), E(sin, m_sin), E(cos, m_cos), E(log, m_log), E(log10, m_log10),
    E(pow, m_pow), E(fmod, m_fmod), E(atan2, m_atan2),
    E(acosf, m_acosf), E(asinf, m_asinf), E(expf, m_expf), E(ceilf, m_ceilf), E(fabsf, m_fabsf), E(tanf, m_tanf),
    E(sqrtf, m_sqrtf), E(floorf, m_floorf), E(sinf, m_sinf), E(cosf, m_cosf), E(logf, m_logf),
    E(atan2f, m_atan2f), E(powf, m_powf), E(fmodf, m_fmodf),
    E(ldexp, m_ldexp), E(frexp, m_frexp), E(modf, m_modf),
    E(_Sin, m_Sin), E(_FSin, m_FSin), E(_Log, m_Log), E(_FLog, m_FLog), E(_Sinh, m_Sinh), E(_Cosh, m_Cosh),
    E(_Znwj, l_new), E(_Znaj, l_new), E(_ZnwjRKSt9nothrow_t, l_new), E(_ZdlPv, l_free), E(_ZdaPv, l_free),
    E(_ZNSt6_MutexC1Ev, l_dtor_this), E(_ZNSt6_MutexD1Ev, l_mtx_dtor), E(_ZNSt6_Mutex5_LockEv, l_mtx_lock),
    E(_ZNSt6_Mutex7_UnlockEv, l_mtx_unlock), E(_ZNSt8ios_base4InitD1Ev, l_dtor_this), E(_ZNSt6_WinitD1Ev, l_dtor_this),
    E(wcscpy, l_wcscpy), E(wcsncpy, l_wcsncpy), E(wcscmp, l_wcscmp), E(wcschr, l_wcschr), E(wcsstr, l_wcsstr),
    E(_Sinx, l_Sinx), E(llabs, l_llabs), E(mbstowcs, l_mbstowcs), E(wcstombs, l_wcstombs),
    E(wmemcpy, l_wmemmove), E(wmemmove, l_wmemmove), E(strcasecmp, l_strcasecmp), E(strncasecmp, l_strncasecmp),
    E(strdup, l_strdup), E(truncf, m_truncf), E(tanhf, m_tanhf), E(atanf, m_atanf), E(ldexpf, m_ldexpf),
    /* sceClib */
    E(sceClibMemcpy, l_memcpy), E(sceClibMemset, l_memset), E(sceClibMemcmp, l_memcmp), E(sceClibMemmove, l_memmove),
    E(sceClibStrrchr, l_strrchr), E(sceClibStrchr, l_strchr), E(sceClibStrncasecmp, l_strncasecmp),
    E(sceClibStrcmp, l_strcmp), E(sceClibStrncmp, l_strncmp), E(sceClibStrnlen, l_strlen), E(sceClibStrncpy, l_strncpy),
    E(sceClibPrintf, cl_Printf), E(sceClibVprintf, cl_Vprintf), E(sceClibSnprintf, cl_Snprintf), E(sceClibVsnprintf, cl_Vsnprintf),
    E(sceClibMspaceCreate, cl_MspaceCreate), E(sceClibMspaceDestroy, cl_MspaceDestroy), E(sceClibMspaceMalloc, cl_MspaceMalloc),
    E(sceClibMspaceMemalign, cl_MspaceMemalign), E(sceClibMspaceFree, cl_MspaceFree), E(sceClibMspaceRealloc, cl_MspaceRealloc),
    E(sceClibMspaceCalloc, cl_MspaceCalloc),
    E(_Lockfilelock, x_nop),
    E(_Unlockfilelock, x_nop),
    E(_Mbtowc, x_mbtowc),
    E(_Wctomb, x_wctomb),
    E(_Stoll, x_Stoll),
    E(_Stoull, x_Stoull),
    E(_Stollx, x_Stollx),
    E(_Stoullx, x_Stoullx),
    E(_Stolx, x_Stolx),
    E(_Stoulx, x_Stoulx),
    E(_Stofx, x_Stofx),
    E(_Stodx, x_Stodx),
    E(_Stoldx, x_Stodx),
    E(_Towctrans, x_this),
    E(ctime, x_ctime),
    E(localtime, x_localtime),
    E(difftime, x_difftime),
    E(div, x_div),
    E(perror, x_perror),
    E(fgetc, x_fgetc),
    E(fputc, x_fputc),
    E(fgetpos, x_fgetpos),
    E(fsetpos, x_fsetpos),
    E(setvbuf, x_nop),
    E(swprintf, x_swprintf),
    E(vswprintf, x_vswprintf),
    E(swscanf, x_swscanf),
    E(_FDtest, x_FDtest),
    E(_FSinx, x_FSinx),
    E(ldexpl, x_ldexpl),
    E(_ZNSt8ios_base5_InitEv, x_this),
    E(_ZNSt8ios_base5clearENSt5_IosbIiE8_IostateEb, x_this),
    E(_ZNSt8ios_baseD2Ev, x_this),
    E(_ZSt11_Xbad_allocv, x_throw),
    E(_ZSt14_Xlength_errorPKc, x_throw),
    E(_ZSt14_Xout_of_rangePKc, x_throw),
    E(_ZSt4setwi, x_setw),
    E(_ZSt7_FiopenPKcNSt5_IosbIiE9_OpenmodeEi, x_Fiopen),
    { 0, 0, 0 }
};
