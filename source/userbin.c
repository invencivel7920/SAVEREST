// userbin.c - leitor de dump da particao USER (FAT32 + AES-128-XTS) e catalogo de saves
//
// Fontes: Switchbrew "Flash Filesystem" (USER = BIS key 3, XTS, setor 0x4000, tweak Nintendo
// big-endian) e "Savegames" (cabecalho DISF, Extra data em 0x6D8/0x8D8).
#include "userbin.h"
#include "common.h"
#include <stdlib.h>
#include <string.h>
#include <inttypes.h>
#include <errno.h>
#include <stdarg.h>
#include <sys/stat.h>

#define BLK       0x4000
#define NCACHE    16
#define MAXPARTS  64
#define HDR_READ  0x5000          // cobre os dois cabecalhos (0x0 e 0x4000) ate o Extra data B

typedef struct { u64 idx; bool valid; u8 d[BLK]; } CBlk;

struct Vol {
    FILE* fp[MAXPARTS];
    u64   psize[MAXPARTS], pstart[MAXPARTS];
    int   np;
    u64   total;
    bool  enc;
    Aes128Context dctx, tctx;     // dados (decifrar) e tweak (cifrar)
    CBlk* cache;
    // FAT32
    u32 bps, spc, rsvd, nfat, fatsz, root, max_cluster;
    u64 fat_off, data_off, cluster_bytes;
};

static u16 le16(const u8* p) { return (u16)(p[0] | (p[1] << 8)); }
static u32 le32(const u8* p) { return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24); }
static u64 le64(const u8* p) { return (u64)le32(p) | ((u64)le32(p + 4) << 32); }

static void seterr(char* err, size_t n, const char* fmt, ...) __attribute__((format(printf, 3, 4)));
static void seterr(char* err, size_t n, const char* fmt, ...)
{
    if (!err || !n) return;
    va_list ap; va_start(ap, fmt); vsnprintf(err, n, fmt, ap); va_end(ap);
}

// ---------------------------------------------------------------- leitura bruta e XTS
static bool raw_read(Vol* v, u64 off, void* dst, size_t n)
{
    u8* d = dst;
    if (off + n > v->total) return false;
    while (n) {
        int i = 0;
        while (i + 1 < v->np && off >= v->pstart[i + 1]) i++;
        u64 in = off - v->pstart[i];
        size_t take = n;
        if (in + take > v->psize[i]) take = (size_t)(v->psize[i] - in);
        if (fseeko(v->fp[i], (off_t)in, SEEK_SET) != 0) return false;
        if (fread(d, 1, take, v->fp[i]) != take) return false;
        d += take; off += take; n -= take;
    }
    return true;
}

// x * alpha em GF(2^128), com o byte 0 como menos significativo (padrao XTS)
static void xts_mul_alpha(u8 t[16])
{
    u8 carry = 0;
    for (int i = 0; i < 16; i++) {
        u8 nc = (u8)(t[i] >> 7);
        t[i] = (u8)((t[i] << 1) | carry);
        carry = nc;
    }
    if (carry) t[0] ^= 0x87;
}

// Decifra um setor de 0x4000 bytes. Tweak Nintendo: numero do setor em big-endian.
static void xts_decrypt_sector(Vol* v, u64 sector, u8* data)
{
    u8 t[16], tmp[16];
    for (int i = 15; i >= 0; i--) { t[i] = (u8)sector; sector >>= 8; }
    memcpy(tmp, t, 16);
    aes128EncryptBlock(&v->tctx, t, tmp);
    for (size_t o = 0; o < BLK; o += 16) {
        u8 x[16], y[16];
        for (int i = 0; i < 16; i++) x[i] = (u8)(data[o + i] ^ t[i]);
        aes128DecryptBlock(&v->dctx, y, x);
        for (int i = 0; i < 16; i++) data[o + i] = (u8)(y[i] ^ t[i]);
        xts_mul_alpha(t);
    }
}

static void cache_flush(Vol* v) { for (int i = 0; i < NCACHE; i++) v->cache[i].valid = false; }

static const u8* blk_get(Vol* v, u64 idx)
{
    CBlk* c = &v->cache[idx % NCACHE];
    if (c->valid && c->idx == idx) return c->d;
    u64 off = idx * BLK;
    if (off >= v->total) return NULL;
    u64 left = v->total - off;
    size_t avail = left < BLK ? (size_t)left : BLK;
    memset(c->d, 0, BLK);
    c->valid = false;
    if (!raw_read(v, off, c->d, avail)) return NULL;
    if (v->enc) xts_decrypt_sector(v, idx, c->d);
    c->idx = idx; c->valid = true;
    return c->d;
}

static bool vol_read(Vol* v, u64 off, void* dst, size_t n)
{
    u8* d = dst;
    if (off + n > v->total) return false;
    while (n) {
        const u8* b = blk_get(v, off / BLK);
        if (!b) return false;
        size_t within = (size_t)(off % BLK);
        size_t take = BLK - within;
        if (take > n) take = n;
        memcpy(d, b + within, take);
        d += take; off += take; n -= take;
    }
    return true;
}

// ---------------------------------------------------------------- FAT32
static bool fat_probe(Vol* v)
{
    u8 b[512];
    if (!vol_read(v, 0, b, sizeof b)) return false;
    if (b[510] != 0x55 || b[511] != 0xAA) return false;
    u32 bps = le16(b + 11), spc = b[13], rsvd = le16(b + 14), nfat = b[16];
    u32 rootent = le16(b + 17), fsz16 = le16(b + 22), fsz32 = le32(b + 36), root = le32(b + 44);
    u64 tot = le16(b + 19) ? le16(b + 19) : le32(b + 32);
    if (!(bps == 512 || bps == 1024 || bps == 2048 || bps == 4096)) return false;
    if (!spc || (spc & (spc - 1)) || spc > 128) return false;
    if (!rsvd || nfat < 1 || nfat > 2 || rootent != 0 || fsz16 != 0 || !fsz32 || root < 2 || !tot) return false;
    u64 data_start = (u64)rsvd + (u64)nfat * fsz32;
    if (data_start >= tot || tot * bps > v->total + bps) return false;
    v->bps = bps; v->spc = spc; v->rsvd = rsvd; v->nfat = nfat; v->fatsz = fsz32; v->root = root;
    v->fat_off = (u64)rsvd * bps;
    v->data_off = data_start * bps;
    v->cluster_bytes = (u64)spc * bps;
    v->max_cluster = (u32)((tot - data_start) / spc) + 1;
    return true;
}

static bool fat_valid(Vol* v, u32 c) { return c >= 2 && c <= v->max_cluster; }

static u32 fat_next(Vol* v, u32 c)
{
    u8 b[4];
    if (!fat_valid(v, c) || !vol_read(v, v->fat_off + (u64)c * 4, b, 4)) return 0;
    return le32(b) & 0x0FFFFFFF;
}

typedef struct { char name[256]; u8 attr; u32 cluster; u32 size; } DEnt;
typedef bool (*DentCb)(const DEnt*, void*);

static const int LFN_OFFS[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };

static int fat_iter(Vol* v, u32 cl, DentCb cb, void* ud)
{
    u8* buf = malloc((size_t)v->cluster_bytes);
    if (!buf) return -1;
    char lfn[21 * 13 + 1] = {0};
    int lfn_n = 0, lfn_seq = 0;
    u8 lfn_chk = 0;
    u32 guard = 0;
    int rc = -1;

    while (fat_valid(v, cl) && guard++ <= v->max_cluster) {
        if (!vol_read(v, v->data_off + (u64)(cl - 2) * v->cluster_bytes, buf, (size_t)v->cluster_bytes)) break;
        for (size_t o = 0; o < v->cluster_bytes; o += 32) {
            const u8* e = buf + o;
            if (e[0] == 0x00) { rc = 0; goto done; }
            if (e[0] == 0xE5) { lfn_n = 0; continue; }
            u8 attr = e[11];
            if (attr == 0x0F) {
                int seq = e[0] & 0x1F;
                if (seq < 1 || seq > 20) { lfn_n = 0; continue; }
                if (e[0] & 0x40) {
                    lfn_n = seq; lfn_seq = seq; lfn_chk = e[13];
                    memset(lfn, 0, sizeof lfn);
                } else if (lfn_n == 0 || seq != lfn_seq - 1) {
                    lfn_n = 0; continue;
                } else {
                    lfn_seq = seq;
                }
                for (int k = 0; k < 13; k++) {
                    u16 ch = le16(e + LFN_OFFS[k]);
                    if (ch == 0xFFFF) continue;
                    lfn[(seq - 1) * 13 + k] = ch == 0 ? 0 : (ch < 0x80 ? (char)ch : '?');
                }
                continue;
            }
            if (attr & 0x08) { lfn_n = 0; continue; }   // rotulo do volume

            DEnt d;
            memset(&d, 0, sizeof d);
            d.attr = attr;
            d.cluster = ((u32)le16(e + 20) << 16) | le16(e + 26);
            d.size = le32(e + 28);

            bool use_lfn = false;
            if (lfn_n > 0 && lfn_seq == 1) {
                u8 sum = 0;
                for (int i = 0; i < 11; i++) sum = (u8)(((sum & 1) ? 0x80 : 0) + (sum >> 1) + e[i]);
                use_lfn = sum == lfn_chk;
            }
            if (use_lfn) {
                snprintf(d.name, sizeof d.name, "%.255s", lfn);
            } else {
                char base[9] = {0}, ext[4] = {0};
                memcpy(base, e, 8); memcpy(ext, e + 8, 3);
                if ((u8)base[0] == 0x05) base[0] = (char)0xE5;
                for (int i = 7; i >= 0 && base[i] == ' '; i--) base[i] = 0;
                for (int i = 2; i >= 0 && ext[i] == ' '; i--) ext[i] = 0;
                if (e[12] & 0x08) lower(base);
                if (e[12] & 0x10) lower(ext);
                if (ext[0]) snprintf(d.name, sizeof d.name, "%s.%s", base, ext);
                else snprintf(d.name, sizeof d.name, "%s", base);
            }
            lfn_n = 0;
            if (is_dot(d.name)) continue;
            if (!cb(&d, ud)) { rc = 0; goto done; }
        }
        cl = fat_next(v, cl);
        if (cl >= 0x0FFFFFF8) { rc = 0; break; }
    }
done:
    free(buf);
    return rc;
}

static bool ci_eq(const char* a, const char* b)
{
    for (; *a && *b; a++, b++) {
        char x = *a, y = *b;
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y) return false;
    }
    return *a == *b;
}

typedef struct { const char* want; DEnt out; bool found; } FindCtx;
static bool find_cb(const DEnt* d, void* ud)
{
    FindCtx* f = ud;
    if (ci_eq(d->name, f->want)) { f->out = *d; f->found = true; return false; }
    return true;
}

static bool fat_find(Vol* v, u32 dir, const char* name, DEnt* out)
{
    FindCtx f; memset(&f, 0, sizeof f); f.want = name;
    if (fat_iter(v, dir, find_cb, &f) != 0 || !f.found) return false;
    *out = f.out;
    return true;
}

static bool fat_read_at(Vol* v, u32 first, u32 size, u64 off, void* dst, size_t n)
{
    if (off + n > size) return false;
    u32 cl = first;
    u64 skip = off / v->cluster_bytes;
    for (u64 i = 0; i < skip; i++) {
        u32 nx = fat_next(v, cl);
        if (!fat_valid(v, nx)) return false;
        cl = nx;
    }
    size_t within = (size_t)(off % v->cluster_bytes);
    u8* d = dst;
    while (n) {
        if (!fat_valid(v, cl)) return false;
        size_t take = (size_t)v->cluster_bytes - within;
        if (take > n) take = n;
        if (!vol_read(v, v->data_off + (u64)(cl - 2) * v->cluster_bytes + within, d, take)) return false;
        d += take; n -= take; within = 0;
        if (n) cl = fat_next(v, cl);
    }
    return true;
}

// ---------------------------------------------------------------- abrir
int ub_parse_keys(const char* path, u8 bis[4][32], bool have[4])
{
    FILE* f = fopen(path, "r");
    if (!f) return -1;
    for (int i = 0; i < 4; i++) have[i] = false;
    char line[512];
    while (fgets(line, sizeof line, f)) {
        char* eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        char* k = line;
        while (*k == ' ' || *k == '\t') k++;
        for (char* e = k + strlen(k); e > k && (e[-1] == ' ' || e[-1] == '\t'); ) *--e = 0;
        if (strlen(k) != 10 || strncmp(k, "bis_key_0", 9) != 0 || k[9] < '0' || k[9] > '3') continue;
        int idx = k[9] - '0';
        char* val = eq + 1;
        while (*val == ' ' || *val == '\t') val++;
        size_t l = strlen(val);
        while (l && (val[l - 1] == '\n' || val[l - 1] == '\r' || val[l - 1] == ' ')) val[--l] = 0;
        if (l != 64 || !is_hex(val, 64)) continue;
        for (int i = 0; i < 32; i++) {
            unsigned x; sscanf(val + i * 2, "%2x", &x);
            bis[idx][i] = (u8)x;
        }
        have[idx] = true;
    }
    fclose(f);
    return 0;
}

static bool open_parts(Vol* v, const char* path, char* err, size_t nerr)
{
    size_t l = strlen(path);
    char base[512];
    bool split = l > 3 && strcmp(path + l - 3, ".00") == 0;
    snprintf(base, sizeof base, "%.*s", split ? (int)(l - 3) : (int)l, path);
    for (int i = 0; i < MAXPARTS; i++) {
        char p[560];
        if (split) snprintf(p, sizeof p, "%s.%02d", base, i); else snprintf(p, sizeof p, "%s", base);
        struct stat st;
        if (stat(p, &st) != 0) break;
        FILE* f = fopen(p, "rb");
        if (!f) { seterr(err, nerr, "nao consegui abrir %s", p); return false; }
        v->fp[v->np] = f;
        v->psize[v->np] = (u64)st.st_size;
        v->pstart[v->np] = v->total;
        v->total += (u64)st.st_size;
        v->np++;
        if (!split) break;
    }
    if (v->np == 0) { seterr(err, nerr, "arquivo nao encontrado: %s", path); return false; }
    return true;
}

void ub_close(Vol* v)
{
    if (!v) return;
    for (int i = 0; i < v->np; i++) if (v->fp[i]) fclose(v->fp[i]);
    free(v->cache);
    free(v);
}

int ub_open(Vol** out, const char* path, const char* const* keys_paths,
            char* info, size_t ninfo, char* err, size_t nerr)
{
    *out = NULL;
    Vol* v = calloc(1, sizeof *v);
    if (!v) { seterr(err, nerr, "sem memoria"); return -1; }
    v->cache = calloc(NCACHE, sizeof(CBlk));
    if (!v->cache || !open_parts(v, path, err, nerr)) { if (!err || !err[0]) seterr(err, nerr, "sem memoria"); ub_close(v); return -1; }

    if (fat_probe(v)) {
        snprintf(info, ninfo, "direto (sem criptografia), %d parte(s), %" PRIu64 " MiB", v->np, v->total >> 20);
        *out = v; return 0;
    }

    static const int order[4] = {3, 2, 1, 0};   // USER usa a chave 3; as outras entram como reserva
    int found_files = 0;
    for (int f = 0; keys_paths && keys_paths[f]; f++) {
        u8 bis[4][32]; bool have[4] = {false, false, false, false};
        if (ub_parse_keys(keys_paths[f], bis, have) != 0) continue;
        found_files++;
        for (int k = 0; k < 4; k++) {
            int i = order[k];
            if (!have[i]) continue;
            aes128ContextCreate(&v->dctx, bis[i], false);
            aes128ContextCreate(&v->tctx, bis[i] + 16, true);
            v->enc = true;
            cache_flush(v);
            if (fat_probe(v)) {
                snprintf(info, ninfo, "criptografado, BIS key %d, %d parte(s), %" PRIu64 " MiB", i, v->np, v->total >> 20);
                *out = v; return 0;
            }
        }
    }
    if (!found_files) seterr(err, nerr, "volume nao e FAT32 em texto plano e nenhum prod.keys foi encontrado");
    else seterr(err, nerr, "nenhuma chave BIS abriu o volume (prod.keys de outro console, ou nao e a particao USER)");
    ub_close(v);
    return -1;
}

// ---------------------------------------------------------------- catalogo
typedef struct { u64 id; u32 cluster; u32 size; } SaveFile;
typedef struct { SaveFile* a; int n, c, total; bool oom; } ScanCtx;

static bool scan_cb(const DEnt* d, void* ud)
{
    ScanCtx* s = ud;
    if ((d->attr & 0x10) || strlen(d->name) != 16 || !is_hex(d->name, 16)) return true;
    s->total++;
    if (s->n == s->c) {
        int nc = s->c ? s->c * 2 : 64;
        SaveFile* p = realloc(s->a, (size_t)nc * sizeof *p);
        if (!p) { s->oom = true; return false; }
        s->a = p; s->c = nc;
    }
    s->a[s->n].id = strtoull(d->name, NULL, 16);
    s->a[s->n].cluster = d->cluster;
    s->a[s->n].size = d->size;
    s->n++;
    return true;
}

static bool magic_at(const u8* b, size_t off, const char* m) { return memcmp(b + off, m, 4) == 0; }

static bool parse_extra(const u8* p, CatEntry* c)
{
    c->tid = le64(p);
    memcpy(c->uid, p + 8, 16);
    u64 sys_id = le64(p + 0x18);
    c->type = p[0x20];
    c->index = le16(p + 0x22);
    c->owner_id = le64(p + 0x40);
    c->data_size = (s64)le64(p + 0x58);
    c->journal_size = (s64)le64(p + 0x60);
    c->commit_id = le64(p + 0x68);
    if (c->type > 6) return false;
    if (c->tid == 0 && sys_id == 0) return false;
    if (c->data_size <= 0 || c->data_size > (s64)1 << 34) return false;
    if (c->journal_size < 0 || c->journal_size > (s64)1 << 34) return false;
    return true;
}

int ub_scan(Vol* v, CatEntry** out, int* n, int* total_files, char* err, size_t nerr)
{
    *out = NULL; *n = 0; *total_files = 0;
    DEnt save;
    if (!fat_find(v, v->root, "save", &save) || !(save.attr & 0x10)) {
        seterr(err, nerr, "pasta /save nao encontrada no volume");
        return -1;
    }
    ScanCtx sc; memset(&sc, 0, sizeof sc);
    if (fat_iter(v, save.cluster, scan_cb, &sc) != 0 || sc.oom) {
        free(sc.a);
        seterr(err, nerr, "falha ao listar /save");
        return -1;
    }
    *total_files = sc.total;

    CatEntry* cat = calloc((size_t)(sc.n ? sc.n : 1), sizeof *cat);
    if (!cat) { free(sc.a); seterr(err, nerr, "sem memoria"); return -1; }
    int cn = 0;
    u8 hdr[HDR_READ];

    for (int i = 0; i < sc.n; i++) {
        SaveFile* f = &sc.a[i];
        if (f->size < 0xAD8) continue;
        size_t want = f->size < HDR_READ ? f->size : HDR_READ;
        memset(hdr, 0, sizeof hdr);
        if (!fat_read_at(v, f->cluster, f->size, 0, hdr, want)) continue;

        bool have_best = false;
        CatEntry best; memset(&best, 0, sizeof best);
        for (size_t h = 0; h <= 0x4000; h += 0x4000) {
            if (h + 0xAD8 > want) break;
            if (!magic_at(hdr, h + 0x100, "DISF")) continue;
            bool lay = magic_at(hdr, h + 0x300, "DPFS") && magic_at(hdr, h + 0x344, "IVFC") &&
                       magic_at(hdr, h + 0x408, "JNGL") && magic_at(hdr, h + 0x608, "SAVE") &&
                       magic_at(hdr, h + 0x650, "RMAP") && magic_at(hdr, h + 0x690, "RMAP");
            static const size_t ex[2] = {0x6D8, 0x8D8};
            for (int k = 0; k < 2; k++) {
                CatEntry c; memset(&c, 0, sizeof c);
                if (!parse_extra(hdr + h + ex[k], &c)) continue;
                c.layout_ok = lay;
                if (!have_best || c.commit_id > best.commit_id) { best = c; have_best = true; }
            }
        }
        if (!have_best) continue;
        best.save_id = f->id;
        best.file_size = f->size;
        best.file_cluster = f->cluster;
        cat[cn++] = best;
    }
    free(sc.a);
    *out = cat; *n = cn;
    return 0;
}

// ---------------------------------------------------------------- extracao bruta
static unsigned g_crc_tab[256];
static bool g_crc_init = false;
static unsigned crc32_update(unsigned crc, const u8* p, size_t n)
{
    if (!g_crc_init) {
        for (unsigned i = 0; i < 256; i++) {
            unsigned c = i;
            for (int k = 0; k < 8; k++) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            g_crc_tab[i] = c;
        }
        g_crc_init = true;
    }
    crc = ~crc;
    while (n--) crc = g_crc_tab[(crc ^ *p++) & 0xFF] ^ (crc >> 8);
    return ~crc;
}

int ub_extract(Vol* v, const CatEntry* e, const char* dst, unsigned* crc_out, char* err, size_t nerr)
{
    u8* buf = malloc((size_t)v->cluster_bytes);
    if (!buf) { seterr(err, nerr, "sem memoria"); return -1; }
    FILE* out = fopen(dst, "wb");
    if (!out) { free(buf); seterr(err, nerr, "nao consegui criar %s (errno %d)", dst, errno); return -1; }

    unsigned crc = 0;
    u64 remaining = e->file_size;
    u32 cl = e->file_cluster;
    u8 first[0x200];
    bool got_first = false;
    int rc = 0;
    while (remaining) {
        if (!fat_valid(v, cl) ||
            !vol_read(v, v->data_off + (u64)(cl - 2) * v->cluster_bytes, buf, (size_t)v->cluster_bytes)) {
            seterr(err, nerr, "falha lendo o save %016" PRIx64 " do volume", e->save_id);
            rc = -1; break;
        }
        size_t take = remaining < v->cluster_bytes ? (size_t)remaining : (size_t)v->cluster_bytes;
        if (!got_first && take >= sizeof first) { memcpy(first, buf, sizeof first); got_first = true; }
        crc = crc32_update(crc, buf, take);
        if (fwrite(buf, 1, take, out) != take) { seterr(err, nerr, "falha escrevendo %s (errno %d)", dst, errno); rc = -1; break; }
        remaining -= take;
        if (remaining) cl = fat_next(v, cl);
    }
    if (fclose(out) != 0 && rc == 0) { seterr(err, nerr, "falha ao fechar %s", dst); rc = -1; }
    if (rc == 0 && (!got_first || !magic_at(first, 0x100, "DISF"))) {
        seterr(err, nerr, "o conteudo extraido nao comeca com DISF");
        rc = -1;
    }
    if (rc == 0) {   // le de volta e confere
        FILE* in = fopen(dst, "rb");
        unsigned c2 = 0; u64 total = 0; size_t n;
        if (!in) { seterr(err, nerr, "nao consegui reler %s", dst); rc = -1; }
        else {
            while ((n = fread(buf, 1, (size_t)v->cluster_bytes, in)) > 0) { c2 = crc32_update(c2, buf, n); total += n; }
            fclose(in);
            if (total != e->file_size || c2 != crc) { seterr(err, nerr, "verificacao falhou (tamanho/CRC) em %s", dst); rc = -1; }
        }
    }
    free(buf);
    if (rc != 0) remove(dst);
    else if (crc_out) *crc_out = crc;
    return rc;
}

// ---------------------------------------------------------------- csv do catalogo
int cat_save(const char* path, const CatEntry* c, int n)
{
    FILE* f = fopen(path, "w");
    if (!f) return -1;
    fprintf(f, "tid,uid,type,index,save_id,owner_id,data_size,journal_size,commit_id,file_size,layout_ok\n");
    for (int i = 0; i < n; i++) {
        char uid[33];
        for (int k = 0; k < 16; k++) snprintf(uid + k * 2, 3, "%02x", c[i].uid[k]);
        fprintf(f, "%016" PRIx64 ",%s,%u,%u,%016" PRIx64 ",%016" PRIx64 ",%" PRId64 ",%" PRId64 ",%" PRIx64 ",%" PRIu64 ",%d\n",
                c[i].tid, uid, c[i].type, c[i].index, c[i].save_id, c[i].owner_id,
                (int64_t)c[i].data_size, (int64_t)c[i].journal_size, c[i].commit_id, c[i].file_size, c[i].layout_ok ? 1 : 0);
    }
    return fclose(f) == 0 ? 0 : -1;
}

int cat_load(const char* path, CatEntry** out, int* n)
{
    *out = NULL; *n = 0;
    FILE* f = fopen(path, "r");
    if (!f) return -1;
    int cap = 64, cnt = 0;
    CatEntry* a = calloc((size_t)cap, sizeof *a);
    char line[512];
    while (a && fgets(line, sizeof line, f)) {
        char uid[40];
        unsigned type, index; int lay;
        u64 tid, sid, own, commit, fsz; int64_t ds, js;
        if (sscanf(line, "%16" SCNx64 ",%32[0-9a-fA-F],%u,%u,%16" SCNx64 ",%16" SCNx64 ",%" SCNd64 ",%" SCNd64 ",%" SCNx64 ",%" SCNu64 ",%d",
                   &tid, uid, &type, &index, &sid, &own, &ds, &js, &commit, &fsz, &lay) != 11) continue;
        if (strlen(uid) != 32) continue;
        if (cnt == cap) {
            cap *= 2;
            CatEntry* p = realloc(a, (size_t)cap * sizeof *a);
            if (!p) break;
            a = p;
        }
        CatEntry* c = &a[cnt++];
        memset(c, 0, sizeof *c);
        c->tid = tid; c->type = (u8)type; c->index = (u16)index; c->save_id = sid; c->owner_id = own;
        c->data_size = ds; c->journal_size = js; c->commit_id = commit; c->file_size = fsz; c->layout_ok = lay != 0;
        for (int k = 0; k < 16; k++) { unsigned x; sscanf(uid + k * 2, "%2x", &x); c->uid[k] = (u8)x; }
    }
    fclose(f);
    if (!a) return -1;
    *out = a; *n = cnt;
    return 0;
}
