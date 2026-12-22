/* The Win32 pieces of the game's glue on macOS and other POSIX hosts (mvc2_posix.h). */
#include <windows.h>
#include <errno.h>
#include <limits.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

#undef fopen
#undef remove

const char *mvc2_host_path(const char *path, char *out, size_t n)
{
    static __thread char buf[PATH_MAX];
    size_t i;
    if (!out) { out = buf; n = sizeof buf; }
    for (i = 0; path[i] && i + 1 < n; i++)
        out[i] = path[i] == '\\' ? '/' : path[i];
    out[i] = 0;
    return out;
}

FILE *mvc2_fopen(const char *path, const char *mode)
{
    char p[PATH_MAX];
    return fopen(mvc2_host_path(path, p, sizeof p), mode);
}

int mvc2_remove(const char *path)
{
    char p[PATH_MAX];
    return remove(mvc2_host_path(path, p, sizeof p));
}

DWORD GetFileAttributesA(const char *path)
{
    char p[PATH_MAX];
    struct stat st;
    if (stat(mvc2_host_path(path, p, sizeof p), &st) != 0) return INVALID_FILE_ATTRIBUTES;
    return S_ISDIR(st.st_mode) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
}

BOOL CreateDirectoryA(const char *path, void *sa)
{
    char p[PATH_MAX];
    (void)sa;
    return mkdir(mvc2_host_path(path, p, sizeof p), 0755) == 0;
}

BOOL MoveFileExA(const char *from, const char *to, DWORD flags)
{
    char a[PATH_MAX], b[PATH_MAX];
    struct stat st;
    mvc2_host_path(from, a, sizeof a);
    mvc2_host_path(to, b, sizeof b);
    if (!(flags & MOVEFILE_REPLACE_EXISTING) && stat(b, &st) == 0) return FALSE;
    return rename(a, b) == 0;
}

BOOL DeleteFileA(const char *path)
{
    char p[PATH_MAX];
    return unlink(mvc2_host_path(path, p, sizeof p)) == 0;
}

BOOL SetCurrentDirectoryA(const char *path)
{
    char p[PATH_MAX];
    return chdir(mvc2_host_path(path, p, sizeof p)) == 0;
}

DWORD GetModuleFileNameA(void *module, char *out, DWORD n)
{
    char raw[PATH_MAX], real[PATH_MAX];
    size_t i, len;
    (void)module;
    if (!n) return 0;
#ifdef __APPLE__
    {
        uint32_t sz = sizeof raw;
        if (_NSGetExecutablePath(raw, &sz) != 0) return 0;
    }
#else
    {
        ssize_t r = readlink("/proc/self/exe", raw, sizeof raw - 1);
        if (r <= 0) return 0;
        raw[r] = 0;
    }
#endif
    if (!realpath(raw, real)) snprintf(real, sizeof real, "%s", raw);
    len = strlen(real);
    if (len >= n) len = n - 1;
    for (i = 0; i < len; i++) out[i] = real[i] == '/' ? '\\' : real[i];
    out[len] = 0;
    return (DWORD)len;
}

DWORD GetEnvironmentVariableA(const char *name, char *out, DWORD n)
{
    const char *v = getenv(name);
    char tmp[PATH_MAX];
    size_t len;
    /* %LOCALAPPDATA% (developer builds keep their data there): ~/Library/Application Support on macOS. */
    if (!v && !strcmp(name, "LOCALAPPDATA") && getenv("HOME")) {
#ifdef __APPLE__
        snprintf(tmp, sizeof tmp, "%s/Library/Application Support", getenv("HOME"));
#else
        snprintf(tmp, sizeof tmp, "%s/.local/share", getenv("HOME"));
#endif
        v = tmp;
    }
    if (!v) return 0;
    len = strlen(v);
    if (len + 1 > n) return (DWORD)(len + 1);
    memcpy(out, v, len + 1);
    return (DWORD)len;
}

BOOL SetEnvironmentVariableA(const char *name, const char *value)
{
    return (value ? setenv(name, value, 1) : unsetenv(name)) == 0;
}

int _putenv_s(const char *name, const char *value)
{
    /* As on Windows, an empty value removes the variable. */
    return (value && *value ? setenv(name, value, 1) : unsetenv(name)) == 0 ? 0 : errno;
}

/* ── INI files ─────────────────────────────────────────────────────────────── */

static char *ini_read(const char *file)
{
    char p[PATH_MAX];
    FILE *f = fopen(mvc2_host_path(file, p, sizeof p), "rb");
    char *buf;
    long n;
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    buf = (char *)malloc((size_t)(n > 0 ? n : 0) + 1);
    if (buf) { n = n > 0 ? (long)fread(buf, 1, (size_t)n, f) : 0; buf[n] = 0; }
    fclose(f);
    return buf;
}

static void trim(const char **b, const char **e)
{
    while (*b < *e && (**b == ' ' || **b == '\t')) (*b)++;
    while (*e > *b && ((*e)[-1] == ' ' || (*e)[-1] == '\t' || (*e)[-1] == '\r')) (*e)--;
}

/* Find key in sec. Returns the value's span, and the span of the whole section (for writing). */
typedef struct { const char *sec_end; const char *line, *line_end; const char *val, *val_end; int sec_found; } IniHit;

static int ini_find(const char *text, const char *sec, const char *key, IniHit *h)
{
    const char *p = text;
    int in = 0;
    memset(h, 0, sizeof *h);
    while (p && *p) {
        const char *e = strchr(p, '\n'), *b = p, *le;
        if (!e) e = p + strlen(p);
        le = e;
        trim(&b, &le);
        if (b < le && *b == '[') {
            const char *c = memchr(b, ']', (size_t)(le - b));
            if (in) { h->sec_end = p; return 0; }
            if (c && (size_t)(c - b - 1) == strlen(sec) && !strncasecmp(b + 1, sec, strlen(sec))) { in = 1; h->sec_found = 1; }
        } else if (in && b < le && *b != ';' && *b != '#') {
            const char *eq = memchr(b, '=', (size_t)(le - b));
            if (eq) {
                const char *kb = b, *ke = eq, *vb = eq + 1, *ve = le;
                trim(&kb, &ke);
                trim(&vb, &ve);
                if ((size_t)(ke - kb) == strlen(key) && !strncasecmp(kb, key, strlen(key))) {
                    h->line = p; h->line_end = *e ? e + 1 : e;
                    h->val = vb; h->val_end = ve;
                    return 1;
                }
            }
        }
        p = *e ? e + 1 : e;
    }
    if (in) h->sec_end = p;
    return 0;
}

DWORD GetPrivateProfileStringA(const char *sec, const char *key, const char *def, char *out, DWORD n, const char *file)
{
    char *t = ini_read(file);
    IniHit h;
    const char *v = def ? def : "";
    size_t len;
    if (!n) { free(t); return 0; }
    if (t && sec && key && ini_find(t, sec, key, &h)) {
        len = (size_t)(h.val_end - h.val);
        if (len >= 2 && (h.val[0] == '"' || h.val[0] == '\'') && h.val_end[-1] == h.val[0]) { h.val++; len -= 2; }
        if (len >= n) len = n - 1;
        memcpy(out, h.val, len);
        out[len] = 0;
        free(t);
        return (DWORD)len;
    }
    free(t);
    len = strlen(v);
    if (len >= n) len = n - 1;
    memcpy(out, v, len);
    out[len] = 0;
    return (DWORD)len;
}

UINT GetPrivateProfileIntA(const char *sec, const char *key, int def, const char *file)
{
    char v[64];
    if (!GetPrivateProfileStringA(sec, key, "", v, sizeof v, file) || !v[0]) return (UINT)def;
    if ((v[0] < '0' || v[0] > '9') && v[0] != '-' && v[0] != '+') return 0;
    return (UINT)strtol(v, NULL, 0);
}

BOOL WritePrivateProfileStringA(const char *sec, const char *key, const char *value, const char *file)
{
    char p[PATH_MAX], tmp[PATH_MAX];
    char *t = ini_read(file);
    const char *text = t ? t : "";
    IniHit h;
    FILE *f;
    if (!sec || !key) { free(t); return FALSE; }       /* whole-section edits: not used by the game */
    mvc2_host_path(file, p, sizeof p);
    snprintf(tmp, sizeof tmp, "%s.tmp", p);
    if (!(f = fopen(tmp, "wb"))) { free(t); return FALSE; }
    if (ini_find(text, sec, key, &h)) {
        fwrite(text, 1, (size_t)(h.line - text), f);
        if (value) fprintf(f, "%s=%s\n", key, value);
        fputs(h.line_end, f);
    } else if (!value) {
        fputs(text, f);
    } else if (h.sec_found) {
        const char *at = h.sec_end ? h.sec_end : text + strlen(text);
        fwrite(text, 1, (size_t)(at - text), f);
        if (at > text && at[-1] != '\n') fputc('\n', f);
        fprintf(f, "%s=%s\n", key, value);
        fputs(at, f);
    } else {
        fputs(text, f);
        if (text[0] && text[strlen(text) - 1] != '\n') fputc('\n', f);
        fprintf(f, "[%s]\n%s=%s\n", sec, key, value);
    }
    fclose(f);
    free(t);
    return rename(tmp, p) == 0;
}

/* ── Netplay helpers ───────────────────────────────────────────────────────── */

#include <ftw.h>
static int rm_one(const char *p, const struct stat *st, int flag, struct FTW *ftw)
{
    (void)st; (void)flag; (void)ftw;
    return remove(p);
}
/* Delete a folder and everything in it (SHFileOperation FO_DELETE). */
void mvc2_posix_rmtree(const char *path)
{
    char p[PATH_MAX];
    nftw(mvc2_host_path(path, p, sizeof p), rm_one, 16, FTW_DEPTH | FTW_PHYS);
}

/* Which build this is, the same on every copy of the same executable: its Mach-O UUID (the linker's hash of the
 * image), folded to 32 bits. Two PCs refuse each other's netplay when theirs differ. */
#ifdef __APPLE__
#include <mach-o/loader.h>
uint32_t mvc2_posix_build_id(void)
{
    const struct mach_header_64 *h = (const struct mach_header_64 *)_dyld_get_image_header(0);
    const uint8_t *p = (const uint8_t *)(h + 1);
    uint32_t i, id = 2166136261u;
    for (i = 0; h && i < h->ncmds; i++) {
        const struct load_command *lc = (const struct load_command *)p;
        if (lc->cmd == LC_UUID) {
            const uint8_t *u = ((const struct uuid_command *)lc)->uuid;
            int k;
            for (k = 0; k < 16; k++) id = (id ^ u[k]) * 16777619u;
            return id;
        }
        p += lc->cmdsize;
    }
    return id;
}
#else
uint32_t mvc2_posix_build_id(void) { return 0x4D564332u; }
#endif
