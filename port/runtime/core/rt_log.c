/* rt_log.c — runtime log (file + stderr/logcat via platform), fatal errors, crash handler. */
#include "rt.h"
#include "../platform.h"
#include <stdarg.h>
#ifdef __ANDROID__
#include <dlfcn.h>
#endif
#include <stdlib.h>
#include <time.h>
#ifdef _WIN32
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#else
#  include <signal.h>
#  include <unistd.h>
#  ifdef __APPLE__
#    include <sys/ucontext.h>
#  endif
#endif

static FILE *g_logf;
static pthread_mutex_t g_log_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_log_level = RT_LOG_INFO;
static char g_meta_dir[1024] = ".";

void rt_set_meta_dir(const char *dir) { snprintf(g_meta_dir, sizeof g_meta_dir, "%s", dir); }
const char *rt_meta_dir(void) { return g_meta_dir; }

void log_open(const char *path) {
    g_logf = fopen(path, "w");
    const char *lv = getenv("GR_LOG_LEVEL");
    if (lv) g_log_level = atoi(lv);
}

static __thread GuestCtx *t_ctx;
void rt_ctx_bind(GuestCtx *c) { t_ctx = c; }
GuestCtx *rt_current_ctx(void) { return t_ctx; }

static void vlog(int level, const char *fmt, va_list ap) {
    if (level < g_log_level) return;
    char buf[2048];
    static const char lv[] = "DIWE";
    double t = rt_time_us() / 1e6;
    int tid = (t_ctx && t_ctx->thread) ? ((KThread *)t_ctx->thread)->uid & 0xffff : 0;
    int n = snprintf(buf, sizeof buf, "[%9.3f %c %04x] ", t, lv[level & 3], tid);
    vsnprintf(buf + n, sizeof buf - (size_t)n, fmt, ap);
    pthread_mutex_lock(&g_log_lock);
    if (g_logf) { fputs(buf, g_logf); fputc('\n', g_logf); fflush(g_logf); }
    plat_log(level, buf);
    pthread_mutex_unlock(&g_log_lock);
}

void rt_log(int level, const char *fmt, ...) {
    va_list ap; va_start(ap, fmt); vlog(level, fmt, ap); va_end(ap);
}

/* ---- diagnostik kamus teks v2 (dipanggil kode hasil recomp) ---- */
static int probe_ok(uint32_t a, uint32_t n) {
    /* image, heap, dan stack guest; di luar itu tidak dibaca */
    return (a >= 0x81000000u && a + n <= 0x827ee000u) || (a >= 0x83000000u && a + n <= 0x90000000u);
}
static uint32_t probe_u32(GuestCtx *c, uint32_t a) {
    uint32_t v = 0;
    if (probe_ok(a, 4)) memcpy(&v, c->mem + a, 4);
    return v;
}
/* salin string guest (char atau wchar 16-bit) menjadi ASCII */
static void probe_str(char *out, size_t cap, GuestCtx *c, uint32_t a, int wide) {
    size_t i = 0;
    for (; i + 1 < cap && probe_ok(a, 2); i++, a += wide ? 2u : 1u) {
        unsigned ch = c->mem[a];
        if (wide) ch |= (unsigned)c->mem[a + 1] << 8;
        if (!ch) break;
        out[i] = (ch >= 32 && ch < 127) ? (char)ch : '?';
    }
    out[i] = 0;
}
static void probe_dict(GuestCtx *c, const char *tag, uint32_t d) {
    RT_LOGI("P3   %s=%08x isi=%08x jumlah=%u tabel=%08x", tag, d, probe_u32(c, d + 4),
            probe_u32(c, d + 12) & 0xffffu, probe_u32(c, d + 16));
}
static int probe_readable(uint32_t a, uint32_t n) {
    return probe_ok(a, n) && mem_is_committed(a) && mem_is_committed(a + n - 1);
}
static void probe_hex(GuestCtx *c, const char *tag, uint32_t a, uint32_t len) {
    a &= ~3u;
    for (uint32_t o = 0; o < len && probe_readable(a + o, 16); o += 16)
        RT_LOGI("P3   %s %08x: %08x %08x %08x %08x", tag, a + o, probe_u32(c, a + o),
                probe_u32(c, a + o + 4), probe_u32(c, a + o + 8), probe_u32(c, a + o + 12));
}
/* alamat kembali yang mungkin di stack guest (rantai pemanggil) */
static uint32_t probe_chain(GuestCtx *c, uint32_t sp, uint32_t *out, int max) {
    uint32_t h = 2166136261u;
    int n = 0;
    for (uint32_t a = sp & ~3u; a < sp + 0x1800 && n < max; a += 4) {
        if (!probe_readable(a, 4)) break;
        uint32_t v = probe_u32(c, a);
        if ((v & 1) && v >= 0x81000000u && v < 0x82670000u) {
            out[n++] = v;
            if (n <= 6) h = (h ^ v) * 16777619u;
        }
    }
    while (n < max) out[n++] = 0;
    return h;
}
/* cari nilai 32-bit di data guest; hi dipakai kalau pasangan (kunci 64-bit) */
static void probe_find(GuestCtx *c, const char *tag, uint32_t lo, uint32_t hi, int pair, uint32_t span) {
    static const uint32_t range[2][2] = { { 0x82670000u, 0x827ee000u }, { 0x83000000u, 0x90000000u } };
    int found = 0;
    for (int r = 0; r < 2; r++)
        for (uint32_t page = range[r][0]; page < range[r][1] && found < 16; page += 0x1000) {
            if (!mem_is_committed(page)) continue;
            for (uint32_t a = page; a < page + 0x1000 && found < 16; a += 4) {
                uint32_t v = probe_u32(c, a);
                if (pair ? (v != lo || probe_u32(c, a + 4) != hi) : (v < lo || v > lo + span)) continue;
                found++;
                RT_LOGI("P3   %s ketemu di %08x (nilai %08x)", tag, a, v);
                probe_hex(c, tag, a - 0x30, 0x60);
            }
        }
    RT_LOGI("P3   %s total=%d (maks 16)", tag, found);
}
static pthread_mutex_t g_probe_lock = PTHREAD_MUTEX_INITIALIZER;
void rt_text_probe(GuestCtx *c, uint32_t fn, const uint32_t *in) {
    static struct { uint32_t sig, count; } seen[1024];
    static int nseen, deep;
    uint32_t ret = c->r[0], a0 = in[0], a1 = in[1], a2 = in[2], chain[20];
    char s[200], t[200];
    int lookup = fn != 0x81efe5a8u && fn != 0x81248ea4u;
    if (fn == 0x81efe5a8u) {
        probe_str(s, sizeof s, c, a2, 0);
        if (!strstr(s, ".zts") && !strstr(s, ".ZTS")) return;
    }
    pthread_mutex_lock(&g_probe_lock);
    uint32_t lo = lookup ? probe_u32(c, a1) : 0, hi = lookup ? probe_u32(c, a1 + 4) : 0;
    uint32_t sig = probe_chain(c, in[13], chain, 20);
    sig = (((sig ^ fn) * 16777619u ^ lo) * 16777619u ^ hi) * 16777619u;
    if (!lookup) sig ^= a1 + a2;
    int i = 0;
    while (i < nseen && seen[i].sig != sig) i++;
    if (i == nseen) {
        if (nseen == 1024) goto done;
        seen[nseen++].sig = sig;
    }
    uint32_t n = ++seen[i].count;
    /* DIAGNOSTIC v7 (empty menu list): GR_LIST_LOG=1 logs every text lookup, without thinning, once the Rider Customization title was looked up. */
    if (lookup) {
        static int on = -1, armed, lines;
        if (on < 0) { const char *e = getenv("GR_LIST_LOG"); on = e && *e == '1'; if (on) RT_LOGI("diag v7: GR_LIST_LOG=1"); }
        if (on && lines < 3000) {
            char r[96]; probe_str(r, sizeof r, c, ret, 1);
            if (!strcmp(r, "RIDER CUSTOMIZATION") || !strcmp(r, "Rider Customization")) armed = 1;
            if (armed) { lines++; RT_LOGI("list: kunci=%08x%08x fn=%08x obj=%08x lr=%08x hasil[%s]", hi, lo, fn, a0, in[14], r); }
        }
    }
    if (n & (n - 1)) goto done;   /* catat panggilan ke-1, 2, 4, 8, ... */
    RT_LOGI("P3 #%d ke=%u fn=%08x r0=%08x r1=%08x r2=%08x r3=%08x ret=%08x lr=%08x sp=%08x",
            i, n, fn, a0, a1, a2, in[3], ret, in[14], in[13]);
    if (fn == 0x81efe5a8u) {
        RT_LOGI("P3   path[%s]", s);
    } else if (fn == 0x81248ea4u) {
        probe_str(s, sizeof s, c, a1, 0);
        probe_str(t, sizeof t, c, a2, 0);
        RT_LOGI("P3   load[%s][%s]", s, t);
    } else {
        probe_str(s, 96, c, ret, 1);
        RT_LOGI("P3   kunci=%08x%08x hasil[%s]", hi, lo, s);
    }
    if (n != 1) goto done;
    for (int k = 0; k < 20; k += 5)
        RT_LOGI("P3   stack %08x %08x %08x %08x %08x", chain[k], chain[k + 1], chain[k + 2], chain[k + 3], chain[k + 4]);
    int target = lookup && ((hi == 0xdc99c2bdu && lo == 0x9894aaf4u) || (hi == 0x33ff64f1u && lo == 0x32c2b49du));
    if (target && deep < 12) {
        deep++;
        /* register: sebagian bisa basi karena hasil translasi menyimpannya di variabel lokal */
        RT_LOGI("P3   r4-r11 %08x %08x %08x %08x %08x %08x %08x %08x", in[4], in[5], in[6], in[7], in[8], in[9], in[10], in[11]);
        probe_hex(c, "kunci@", a1 - 0x80, 0x100);
        for (int k = 4; k <= 11; k++)
            if (in[k] >= 0x83000000u) probe_hex(c, "obj", in[k], 0x60);
        probe_hex(c, "stk", in[13], 0x100);
        if (deep <= 5) probe_find(c, "induk", a1 - 0x200, 0, 0, 0x200);
        if (deep == 1 || deep == 6) {
            probe_find(c, "nilai-kunci", lo, hi, 1, 0);
            if (fn == 0x81247d0cu) {
                uint32_t d0 = probe_u32(c, a0), d1 = probe_u32(c, a0 + 4);
                probe_dict(c, "kamus0", d0);
                probe_dict(c, "kamus1", d1);
                probe_hex(c, "kamus1-obj", d1, 0x60);
                probe_hex(c, "kamus1-tabel", probe_u32(c, d1 + 16), 0x80);
            }
        }
    }
done:
    pthread_mutex_unlock(&g_probe_lock);
}

/* ---- guest state dump ---- */
static const char *host_to_guest_fn(void *host_pc, uint32_t *gaddr);

static void dump_guest(FILE *f, GuestCtx *c) {
    if (!c) { fprintf(f, "(no guest context on this thread)\n"); return; }
    KThread *t = (KThread *)c->thread;
    fprintf(f, "guest thread: %s (uid %08x)\n", t ? t->name : "?", t ? (unsigned)t->uid : 0);
    for (int i = 0; i < 16; i += 4)
        fprintf(f, "  r%-2d %08x  r%-2d %08x  r%-2d %08x  r%-2d %08x\n", i, c->r[i], i + 1, c->r[i + 1], i + 2, c->r[i + 2], i + 3, c->r[i + 3]);
    fprintf(f, "  nzcv %d%d%d%d tls %08x\n", c->n, c->z, c->c, c->v, c->tls);
    const char *ln = loader_func_name(c->r[14]);
    fprintf(f, "  lr %08x in %s\n", c->r[14], ln ? ln : "?");
    /* heuristic guest call chain: scan the guest stack for code addresses with the thumb bit */
    fprintf(f, "  stack scan (possible return addresses):\n");
    uint32_t sp = c->r[13];
    int found = 0;
    for (uint32_t a = sp; a < sp + 0x1000 && found < 24; a += 4) {
        if (!mem_is_committed(a)) break;
        uint32_t v = rt_r32_g(a);
        if ((v & 1) && v >= GMAP_EBOOT_BASE && v < GMAP_EBOOT_BASE + g_eboot.seg_memsz[0]) {
            const char *nm = loader_func_name(v);
            fprintf(f, "    [sp+%03x] %08x %s\n", a - sp, v, nm ? nm : "");
            found++;
        }
    }
}

/* guest stack words that point at printable strings (error messages, file names) */
static void dump_stack_strings(FILE *f, GuestCtx *c) {
    if (!c) return;
    fprintf(f, "  strings referenced from the guest stack:\n");
    uint32_t sp = c->r[13]; int n = 0;
    for (uint32_t a = sp; a < sp + 0x800 && n < 24; a += 4) {
        if (!mem_is_committed(a)) break;
        uint32_t v = rt_r32_g(a);
        if (v < 0x80000000u || !mem_is_committed(v)) continue;
        const char *s = (const char *)(g_mem + v);
        int k = 0; while (k < 160 && s[k] >= 0x20 && s[k] < 0x7f) k++;
        if (k >= 6 && (s[k] == 0 || k == 160)) { fprintf(f, "    [sp+%03x] %08x \"%.*s\"\n", a - sp, v, k, s); n++; }
    }
}

void rt_dump_context(const char *why) {
    rt_log(RT_LOG_WARN, "context dump: %s", why);
    pthread_mutex_lock(&g_log_lock);
    FILE *fs[2] = { g_logf, stderr };
    for (int i = 0; i < 2; i++) if (fs[i]) { dump_guest(fs[i], t_ctx); dump_stack_strings(fs[i], t_ctx); fflush(fs[i]); }
    pthread_mutex_unlock(&g_log_lock);
}

static void dump_all(FILE *f, void *host_pc) {
    if (host_pc) {
        uint32_t ga = 0;
        const char *n = host_to_guest_fn(host_pc, &ga);
        fprintf(f, "host pc %p -> guest function %08x %s\n", host_pc, ga, n ? n : "");
    }
    dump_guest(f, t_ctx);
    dump_stack_strings(f, t_ctx);
    imports_dump_recent(f);
}

void rt_fatal(const char *fmt, ...) {
    char msg[1024];
    va_list ap; va_start(ap, fmt); vsnprintf(msg, sizeof msg, fmt, ap); va_end(ap);
    rt_log(RT_LOG_ERROR, "FATAL: %s", msg);
    pthread_mutex_lock(&g_log_lock);
    if (g_logf) { dump_all(g_logf, NULL); fflush(g_logf); }
    dump_all(stderr, NULL);
    pthread_mutex_unlock(&g_log_lock);
    plat_fatal(msg);
    _exit(3);
}

/* ---- host pc -> guest function (active guest table sorted by host pointer) ---- */
typedef struct { uintptr_t host; uint32_t guest; } HostMap;
static HostMap *g_hmap; static uint32_t g_nhmap;
static int hm_cmp(const void *a, const void *b) {
    uintptr_t x = ((const HostMap *)a)->host, y = ((const HostMap *)b)->host; return x < y ? -1 : x > y;
}
static void build_hmap(const struct GuestFnEntry *functions, uint32_t count) {
    g_nhmap = count;
    if (!g_nhmap) return;
    g_hmap = (HostMap *)malloc(sizeof(HostMap) * g_nhmap);
    for (uint32_t i = 0; i < g_nhmap; i++) { g_hmap[i].host = (uintptr_t)functions[i].fn; g_hmap[i].guest = functions[i].addr; }
    qsort(g_hmap, g_nhmap, sizeof(HostMap), hm_cmp);
}
static const char *host_to_guest_fn(void *pc, uint32_t *gaddr) {
    if (!g_hmap) return NULL;
    uintptr_t p = (uintptr_t)pc;
    int lo = 0, hi = (int)g_nhmap - 1, best = -1;
    while (lo <= hi) { int m = (lo + hi) >> 1; if (g_hmap[m].host <= p) { best = m; lo = m + 1; } else hi = m - 1; }
    if (best < 0) return NULL;
    *gaddr = g_hmap[best].guest;
    return loader_func_name(g_hmap[best].guest);
}

static volatile int g_in_crash;
static void crash_report(const char *what, void *pc, void *fault_addr) {
    if (g_in_crash++) _exit(4);
    uintptr_t fa = (uintptr_t)fault_addr;
    char extra[128] = "";
    if (g_mem && fa >= (uintptr_t)g_mem && fa < (uintptr_t)g_mem + 0x100000000ull)
        snprintf(extra, sizeof extra, " (guest address %08x)", (unsigned)(fa - (uintptr_t)g_mem));
    uintptr_t img = 0;
#ifdef _WIN32
    img = (uintptr_t)pc - (uintptr_t)GetModuleHandleA(NULL) + 0x140000000ull;   /* for addr2line -e grport.exe */
#endif
#ifdef __ANDROID__
    {   /* load base of the lib containing the pc, so addr2line/ndk-stack can symbolise: offset = pc - base */
        Dl_info dl; memset(&dl, 0, sizeof dl);
        if (dladdr(pc, &dl) && dl.dli_fbase) {
            img = (uintptr_t)pc - (uintptr_t)dl.dli_fbase;
            rt_log(RT_LOG_ERROR, "CRASH: pc is in %s, load base %p, offset in lib %llx", dl.dli_fname ? dl.dli_fname : "?", dl.dli_fbase, (unsigned long long)img);
        }
    }
#endif
    rt_log(RT_LOG_ERROR, "CRASH: %s at host pc %p (image %llx), fault address %p%s", what, pc, (unsigned long long)img, fault_addr, extra);
    if (g_logf) { dump_all(g_logf, pc); fflush(g_logf); }
    dump_all(stderr, pc);
    char msg[256]; snprintf(msg, sizeof msg, "crash: %s%s", what, extra);
    plat_fatal(msg);
}

#ifdef _WIN32
static LONG WINAPI veh(EXCEPTION_POINTERS *ep) {
    DWORD code = ep->ExceptionRecord->ExceptionCode;
    const char *what = NULL;
    switch (code) {
    case EXCEPTION_ACCESS_VIOLATION: what = "access violation"; break;
    case EXCEPTION_ILLEGAL_INSTRUCTION: what = "illegal instruction"; break;
    case EXCEPTION_INT_DIVIDE_BY_ZERO: what = "integer divide by zero"; break;
    case EXCEPTION_STACK_OVERFLOW: what = "host stack overflow"; break;
    case EXCEPTION_PRIV_INSTRUCTION: what = "privileged instruction"; break;
    default: return EXCEPTION_CONTINUE_SEARCH;
    }
    void *fa = NULL;
    if (code == EXCEPTION_ACCESS_VIOLATION && ep->ExceptionRecord->NumberParameters >= 2)
        fa = (void *)ep->ExceptionRecord->ExceptionInformation[1];
    crash_report(what, ep->ExceptionRecord->ExceptionAddress, fa);
    TerminateProcess(GetCurrentProcess(), 5);
    return EXCEPTION_CONTINUE_SEARCH;
}
void crash_install(const struct GuestFnEntry *functions, uint32_t count) {
    build_hmap(functions, count);
    AddVectoredExceptionHandler(0, veh);   /* 0 = last: lets other handlers (debuggers) go first */
}
#else
static void sig_handler(int sig, siginfo_t *si, void *uc) {
    (void)uc;
    const char *what = sig == SIGSEGV ? "SIGSEGV" : sig == SIGBUS ? "SIGBUS" : sig == SIGILL ? "SIGILL" :
                       sig == SIGFPE ? "SIGFPE" : sig == SIGABRT ? "SIGABRT" : "signal";
    void *pc = NULL;
#if defined(__APPLE__) && defined(__aarch64__)
    pc = (void *)(uintptr_t)__darwin_arm_thread_state64_get_pc(((ucontext_t *)uc)->uc_mcontext->__ss);
#elif defined(__aarch64__)
    pc = (void *)((ucontext_t *)uc)->uc_mcontext.pc;
#elif defined(__x86_64__) && defined(__linux__)
    pc = (void *)((ucontext_t *)uc)->uc_mcontext.gregs[REG_RIP];
#endif
    crash_report(what, pc, si ? si->si_addr : NULL);
    signal(sig, SIG_DFL);
    raise(sig);
}
void crash_install(const struct GuestFnEntry *functions, uint32_t count) {
    build_hmap(functions, count);
    struct sigaction sa; memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = sig_handler; sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    int sigs[] = { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT };
    for (unsigned i = 0; i < sizeof sigs / sizeof sigs[0]; i++) sigaction(sigs[i], &sa, NULL);
}
#endif
