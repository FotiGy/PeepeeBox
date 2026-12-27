/*
 * PeepeeBox - shared high scores (see hiscore.h).
 *
 *          A .HIS file is 434 bytes, little endian, with no checksum:
 *
 *            0x000  u32       the best score
 *            0x004  char[20]  and whose it is
 *            0x018  char[80]  "photoplay hiscore file"
 *            0x068  u32[10]   scores, best first
 *            0x090  char[10][20]  names, in the territory's code page
 *            0x158  u32[10]   the day each was set, 1 = 1 January 1990
 *            0x180  char[10][5]   language ("GRE")
 *
 *          The factory's own scores (100, 90 .. 10) are dated 2006 or earlier.
 *          The games drop them once somebody plays; so does a merge.
 *
 *          The file is smaller than a sector and is rewritten in place, one
 *          sector at a time: neither the FAT nor a directory is ever touched.
 *          Nothing here needs the emulator, so tests/hiscore_test.c runs alone.
 */
#ifndef _FILE_OFFSET_BITS
#    define _FILE_OFFSET_BITS 64
#endif
#ifndef _LARGEFILE64_SOURCE
#    define _LARGEFILE64_SOURCE
#endif
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <86box/hiscore.h>

#ifdef _WIN32
#    include <windows.h>
#    define hs_seek _fseeki64
#else
#    define hs_seek fseeko
#endif

#define HIS_SIZE  434
#define HIS_MAGIC "photoplay hiscore file"
#define TOP       10
#define NAME_LEN  20
#define LANG_LEN  5
#define DAY_MIN   10958 /* 1 January 2020: older ones are the factory's */
#define DAY_MAX   40000
#define MAX_GAMES 256

typedef struct {
    FILE        *f; /* one or the other */
    hiscore_io_t rd, wr;
    uint32_t part, fat_lba, root_lba, data_lba, fat_bytes;
    uint32_t root_sec;
    uint32_t spc;
    uint8_t *fat;
} vol_t;

typedef struct {
    char     game[9];
    uint32_t lba;
} his_t;

typedef struct {
    uint32_t score, day;
    uint8_t  name[NAME_LEN];
    uint8_t  lang[LANG_LEN];
} ent_t;

static uint32_t rd16(const uint8_t *p) { return p[0] | (p[1] << 8); }
static uint32_t rd32(const uint8_t *p) { return rd16(p) | (rd16(p + 2) << 16); }
static void
wr32(uint8_t *p, uint32_t v)
{
    for (int i = 0; i < 4; i++)
        p[i] = (uint8_t) (v >> (8 * i));
}

static FILE *
open_utf8(const char *path, int rw)
{
#ifdef _WIN32
    wchar_t w[2048];
    if (!MultiByteToWideChar(CP_UTF8, 0, path, -1, w, 2048))
        return NULL;
    return _wfopen(w, rw ? L"r+b" : L"rb");
#else
    return fopen(path, rw ? "r+b" : "rb");
#endif
}

static int
rd_sec(vol_t *v, uint32_t lba, uint32_t n, uint8_t *b)
{
    if (v->rd)
        return v->rd(lba, n, b) == 0;
    return (hs_seek(v->f, (int64_t) lba * 512, SEEK_SET) == 0) && (fread(b, 512, n, v->f) == n);
}

static int
wr_sec(vol_t *v, uint32_t lba, uint8_t *b)
{
    if (v->wr)
        return v->wr(lba, 1, b) == 0;
    return (hs_seek(v->f, (int64_t) lba * 512, SEEK_SET) == 0) && (fwrite(b, 512, 1, v->f) == 1);
}

static void
vol_close(vol_t *v)
{
    if (v->f)
        fclose(v->f);
    free(v->fat);
    memset(v, 0, sizeof(*v));
}

/* v->f, or v->rd and v->wr, set. */
static int
vol_mount(vol_t *v)
{
    uint8_t s[512];

    if (!rd_sec(v, 0, 1, s) || (s[510] != 0x55) || (s[511] != 0xAA))
        goto bad;
    for (int i = 0; i < 4 && !v->part; i++) {
        const uint8_t t = s[446 + i * 16 + 4];
        if ((t == 0x04) || (t == 0x06) || (t == 0x0E))
            v->part = rd32(&s[446 + i * 16 + 8]);
    }
    if (!v->part || !rd_sec(v, v->part, 1, s) || (rd16(&s[11]) != 512) || !s[13] || !s[16] || !rd16(&s[22]))
        goto bad;
    v->spc      = s[13];
    v->fat_lba  = v->part + rd16(&s[14]);
    v->fat_bytes = rd16(&s[22]) * 512;
    v->root_lba = v->fat_lba + s[16] * rd16(&s[22]);
    v->root_sec = (rd16(&s[17]) * 32 + 511) / 512;
    v->data_lba = v->root_lba + v->root_sec;
    v->fat      = malloc(v->fat_bytes);
    if (!v->fat || !rd_sec(v, v->fat_lba, v->fat_bytes / 512, v->fat))
        goto bad;
    return 1;
bad:
    vol_close(v);
    return 0;
}

static int
vol_open(vol_t *v, const char *path, int rw)
{
    memset(v, 0, sizeof(*v));
    return path && path[0] && (v->f = open_utf8(path, rw)) && vol_mount(v);
}

static uint32_t clus_lba(const vol_t *v, uint32_t c) { return v->data_lba + (c - 2) * v->spc; }
static uint32_t
fat_next(const vol_t *v, uint32_t c)
{
    return ((c * 2 + 1) < v->fat_bytes) ? rd16(&v->fat[c * 2]) : 0xFFFF;
}

/* Walk a directory (cluster 0: the root). name11: find that one and return its
   cluster; NULL: collect the .HIS files. */
static uint32_t
walk(vol_t *v, uint32_t dir, const char *name11, his_t *his, int *n)
{
    uint8_t  s[512];
    uint32_t guard = 0;

    do {
        const uint32_t base = dir ? clus_lba(v, dir) : v->root_lba;
        const uint32_t cnt  = dir ? v->spc : v->root_sec;
        for (uint32_t i = 0; i < cnt; i++) {
            if (!rd_sec(v, base + i, 1, s))
                return 0;
            for (int o = 0; o < 512; o += 32) {
                const uint8_t *e = &s[o];
                const uint32_t c = rd16(&e[26]);
                if (!e[0])
                    return 0;
                if ((e[0] == 0xE5) || (e[11] & 0x08) || (c < 2))
                    continue;
                if (name11) {
                    if (!memcmp(e, name11, 11) && (e[11] & 0x10))
                        return c;
                } else if (!(e[11] & 0x10) && !memcmp(&e[8], "HIS", 3) && (rd32(&e[28]) == HIS_SIZE) && (*n < MAX_GAMES)) {
                    int l = 8;
                    while (l && (e[l - 1] == ' '))
                        l--;
                    memset(&his[*n], 0, sizeof(his_t));
                    memcpy(his[*n].game, e, (size_t) l);
                    his[(*n)++].lba = clus_lba(v, c);
                }
            }
        }
        if (!dir)
            return 0;
        dir = fat_next(v, dir);
    } while ((dir >= 2) && (dir < 0xFFF0) && (++guard < 65536));
    return 0;
}

static int
find_tables(vol_t *v, his_t *his)
{
    int      n = 0;
    uint32_t d = walk(v, 0, "FOTO       ", NULL, NULL);
    if (d)
        d = walk(v, d, "HISCORE    ", NULL, NULL);
    if (d)
        walk(v, d, NULL, his, &n);
    return n;
}

static int
rd_his(vol_t *v, uint32_t lba, uint8_t *s)
{
    return rd_sec(v, lba, 1, s) && !memcmp(&s[0x18], HIS_MAGIC, sizeof(HIS_MAGIC));
}

/* What follows a name's NUL is left over from longer ones: drop it. */
static void
clean(uint8_t *d, const uint8_t *s, size_t n)
{
    memset(d, 0, n);
    for (size_t i = 0; (i < n - 1) && s[i]; i++)
        d[i] = s[i];
}

static int valid(uint32_t score, uint32_t day) { return score && (score <= 0x7FFFFFFF) && (day >= DAY_MIN) && (day <= DAY_MAX); }

/* The played scores of a table. */
static int
rd_ents(const uint8_t *s, ent_t *e)
{
    int n = 0;
    for (int i = 0; i < TOP; i++) {
        e[n].score = rd32(&s[0x68 + 4 * i]);
        e[n].day   = rd32(&s[0x158 + 4 * i]);
        clean(e[n].name, &s[0x90 + NAME_LEN * i], NAME_LEN);
        clean(e[n].lang, &s[0x180 + LANG_LEN * i], LANG_LEN);
        if (valid(e[n].score, e[n].day))
            n++;
    }
    return n;
}

int
hiscore_export(const char *image, char *out, size_t sz)
{
    vol_t   v;
    his_t  *his;
    uint8_t s[512];
    size_t  pos = 0;
    int     cnt = 0, n;

    if (!sz)
        return -1;
    out[0] = '\0';
    if (!(his = malloc(sizeof(his_t) * MAX_GAMES)))
        return -1;
    if (!vol_open(&v, image, 0)) {
        free(his);
        return -1;
    }
    n = find_tables(&v, his);
    for (int g = 0; g < n; g++) {
        ent_t e[TOP + 1];
        int   k;
        if (!rd_his(&v, his[g].lba, s))
            continue;
        k = rd_ents(s, e);
        for (int i = 0; i < k; i++) {
            char hex[NAME_LEN * 2 + 1] = "";
            char line[128];
            int  l;
            for (int j = 0; e[i].name[j]; j++)
                snprintf(&hex[j * 2], 3, "%02x", e[i].name[j]);
            for (int j = 0; e[i].lang[j]; j++)
                if ((e[i].lang[j] < 'A') || (e[i].lang[j] > 'z'))
                    e[i].lang[j] = 'X';
            l = snprintf(line, sizeof(line), "%s\t%u\t%s\t%u\t%s\n", his[g].game, e[i].score, hex, e[i].day, (char *) e[i].lang);
            if (pos + (size_t) l + 1 > sz)
                break;
            memcpy(&out[pos], line, (size_t) l + 1);
            pos += (size_t) l;
            cnt++;
        }
    }
    vol_close(&v);
    free(his);
    return n ? cnt : -1;
}

static int
hexval(int c)
{
    if ((c >= '0') && (c <= '9'))
        return c - '0';
    c |= 0x20;
    return ((c >= 'a') && (c <= 'f')) ? (c - 'a' + 10) : -1;
}

/* One line, bounded by end. Returns 0 for anything not exactly as written above:
   the text came over a network. */
static int
parse(const char *p, const char *end, char *game, ent_t *e)
{
    const char *f[5];
    size_t      l[5];
    int         n = 0;

    while ((end > p) && ((end[-1] == '\r') || (end[-1] == '\n')))
        end--;
    for (const char *q = p;; q++) {
        if ((q == end) || (*q == '\t')) {
            if (n == 5)
                return 0;
            f[n]   = p;
            l[n++] = (size_t) (q - p);
            p      = q + 1;
            if (q == end)
                break;
        }
    }
    if ((n != 5) || !l[0] || (l[0] > 8) || !l[1] || (l[1] > 10) || (l[2] & 1) || (l[2] > (NAME_LEN - 1) * 2) || !l[3] || (l[3] > 5) || (l[4] > LANG_LEN - 1))
        return 0;
    memset(e, 0, sizeof(*e));
    memset(game, 0, 9);
    memcpy(game, f[0], l[0]);
    uint64_t num[2] = { 0, 0 };
    for (int k = 0; k < 2; k++)
        for (size_t i = 0; i < l[1 + 2 * k]; i++) {
            const char c = f[1 + 2 * k][i];
            if ((c < '0') || (c > '9'))
                return 0;
            num[k] = num[k] * 10 + (uint64_t) (c - '0');
        }
    if ((num[0] > 0x7FFFFFFF) || !valid((uint32_t) num[0], (uint32_t) num[1]))
        return 0;
    e->score = (uint32_t) num[0];
    e->day   = (uint32_t) num[1];
    for (size_t i = 0; i < l[2] / 2; i++) {
        const int a = hexval(f[2][2 * i]), b = hexval(f[2][2 * i + 1]);
        if ((a < 0) || (b < 0) || ((a * 16 + b) < 0x20))
            return 0;
        e->name[i] = (uint8_t) (a * 16 + b);
    }
    memcpy(e->lang, f[4], l[4]);
    return 1;
}

/* Into a list kept best first; the same score by the same name on the same day
   is the same score. */
static void
insert(ent_t *e, int *n, const ent_t *x)
{
    int at = 0;
    for (int i = 0; i < *n; i++)
        if ((e[i].score == x->score) && (e[i].day == x->day) && !memcmp(e[i].name, x->name, NAME_LEN))
            return;
    while ((at < *n) && (e[at].score >= x->score))
        at++;
    if (at >= TOP)
        return;
    if (*n == TOP)
        (*n)--;
    memmove(&e[at + 1], &e[at], sizeof(ent_t) * (size_t) (*n - at));
    e[at] = *x;
    (*n)++;
}

/* Bring the guest's own copies of a table up to date: the disk cache's, DOS's
   buffers', a game's. Only a copy that is byte for byte what the disk held is one. */
static void
patch_mem(uint8_t *mem, size_t memsz, const uint8_t *old, const uint8_t *now)
{
    size_t at = 0x18;
    while (at + HIS_SIZE < memsz) {
        const uint8_t *p = memchr(&mem[at], HIS_MAGIC[0], memsz - HIS_SIZE - at);
        if (!p)
            return;
        at = (size_t) (p - mem);
        if (!memcmp(p, HIS_MAGIC, sizeof(HIS_MAGIC)) && !memcmp(&mem[at - 0x18], old, HIS_SIZE)) {
            memcpy(&mem[at - 0x18], now, HIS_SIZE);
            at += HIS_SIZE - 0x18;
        } else
            at++;
    }
}

/* Merge the lines into one table's sector. */
static int
merge(uint8_t *s, const char *name, const char *text)
{
    uint8_t old[512];
    ent_t   e[TOP + 1], mine[TOP + 1], x;
    char    game[9];
    int     k = 0, added = 0;
    const int m = rd_ents(s, mine);

    for (int i = 0; i < m; i++)
        insert(e, &k, &mine[i]);
    for (const char *p = text; *p;) {
        const char *nl = strchr(p, '\n');
        const char *en = nl ? nl : p + strlen(p);
        if (parse(p, en, game, &x) && !strcmp(game, name)) {
            insert(e, &k, &x);
            added = 1;
        }
        p = nl ? nl + 1 : en;
    }
    if (!added)
        return 0;

    memcpy(old, s, 512);
    /* The record stays if it beats the table: a game may keep it longer. */
    if ((e[0].score > rd32(&s[0])) || (rd32(&s[0]) > 0x7FFFFFFF)) {
        wr32(&s[0], e[0].score);
        memcpy(&s[4], e[0].name, NAME_LEN);
    }
    for (int i = 0; i < TOP; i++) {
        const int on = i < k;
        uint8_t   nm[NAME_LEN];
        /* An entry that has not moved keeps its bytes. */
        clean(nm, &old[0x90 + NAME_LEN * i], NAME_LEN);
        if (on && (rd32(&old[0x68 + 4 * i]) == e[i].score) && (rd32(&old[0x158 + 4 * i]) == e[i].day) && !memcmp(nm, e[i].name, NAME_LEN))
            continue;
        wr32(&s[0x68 + 4 * i], on ? e[i].score : 0);
        wr32(&s[0x158 + 4 * i], on ? e[i].day : 0);
        memset(&s[0x90 + NAME_LEN * i], 0, NAME_LEN);
        if (on) {
            memcpy(&s[0x90 + NAME_LEN * i], e[i].name, NAME_LEN);
            if (e[i].lang[0])
                memcpy(&s[0x180 + LANG_LEN * i], e[i].lang, LANG_LEN);
        }
    }
    return memcmp(old, s, HIS_SIZE) != 0;
}

static int
import_vol(vol_t *v, const char *text, uint8_t *mem, size_t memsz)
{
    his_t   *his = malloc(sizeof(his_t) * MAX_GAMES);
    uint8_t *tab = malloc(512 * MAX_GAMES); /* as they are on the disk */
    uint8_t  s[512];
    int      n = 0, changed = 0;

    if (his && tab)
        n = find_tables(v, his);
    for (int g = 0; g < n; g++)
        if (!rd_his(v, his[g].lba, &tab[512 * g]))
            memset(&tab[512 * g], 0, 512);
    for (int g = 0; g < n; g++) {
        int same = 0;
        memcpy(s, &tab[512 * g], 512);
        if (!s[0x18] || !merge(s, his[g].game, text) || !wr_sec(v, his[g].lba, s))
            continue;
        changed++;
        /* Two games with the same table (both empty, say) could not be told apart
           in memory: that copy is left to age out of the cache. */
        for (int o = 0; o < n; o++)
            same += !memcmp(&tab[512 * o], &tab[512 * g], HIS_SIZE);
        if (mem && (same == 1))
            patch_mem(mem, memsz, &tab[512 * g], s);
    }
    free(tab);
    free(his);
    return n ? changed : -1;
}

int
hiscore_import(const char *image, const char *text)
{
    vol_t v;
    int   r;

    if (!text || !vol_open(&v, image, 1))
        return -1;
    r = import_vol(&v, text, NULL, 0);
    if (fflush(v.f) != 0)
        r = -1;
    vol_close(&v);
    return r;
}

/* Set from the front end's thread, taken by the emulation thread. A pointer swap,
   so neither ever waits for the other. */
#if defined(_MSC_VER) && !defined(__clang__)
#    define swap_ptr(p, v) InterlockedExchangePointer((void *volatile *) (p), (v))
#else
#    define swap_ptr(p, v) __atomic_exchange_n((p), (v), __ATOMIC_ACQ_REL)
#endif
static char *pending = NULL;

void
hiscore_set_pending(const char *text)
{
    char *c = NULL;
    if (text && text[0]) {
        const size_t l = strlen(text);
        if ((l < HISCORE_TEXT_MAX) && (c = malloc(l + 1)))
            memcpy(c, text, l + 1);
    }
    free(swap_ptr(&pending, c));
}

void
hiscore_apply_pending(const char *image)
{
    char *t = swap_ptr(&pending, (char *) NULL);
    if (t)
        hiscore_import(image, t);
    free(t);
}

int
hiscore_have_pending(void)
{
    return *(char *volatile *) &pending != NULL;
}

int
hiscore_apply_live(hiscore_io_t rd, hiscore_io_t wr, uint8_t *mem, size_t memsz)
{
    char *t = swap_ptr(&pending, (char *) NULL);
    vol_t v;
    int   r = -1;

    memset(&v, 0, sizeof(v));
    v.rd = rd;
    v.wr = wr;
    if (t && vol_mount(&v)) {
        r = import_vol(&v, t, mem, memsz);
        vol_close(&v);
    }
    free(t);
    return r;
}
