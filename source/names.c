#include "names.h"
#include "common.h"
#include <ctype.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

#ifndef NAMES_CHUNK
#define NAMES_CHUNK 65536
#endif

// ---------------------------------------------------------------- UTF-8 -> ASCII
//                              C0..FF (64): letras base sem acento; Ae/ae/ss tratados a parte
static const char LATIN1_FOLD[] = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyTy";

static unsigned utf8_next(const unsigned char* s, size_t n, size_t* i)
{
    unsigned char c = s[*i];
    if (c < 0x80) { (*i)++; return c; }
    int len = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 0;
    if (!len || *i + (size_t)len > n) { (*i)++; return 0xFFFD; }
    unsigned v = c & (0xFFu >> (len + 1));
    for (int k = 1; k < len; k++) {
        if ((s[*i + k] & 0xC0) != 0x80) { (*i)++; return 0xFFFD; }
        v = (v << 6) | (s[*i + k] & 0x3F);
    }
    *i += (size_t)len;
    return v;
}

void names_fold(const char* in, char* out, size_t n)
{
    if (!n) return;
    size_t o = 0, i = 0, len = strlen(in);
    bool last_space = true, last_q = false;
    while (i < len) {
        unsigned cp = utf8_next((const unsigned char*)in, len, &i);
        char tmp[4] = {0, 0, 0, 0};
        const char* rep = tmp;
        if (cp < 0x20 || cp == 0x7F || cp == 0xA0) tmp[0] = ' ';
        else if (cp < 0x7F) tmp[0] = (char)cp;
        else if (cp >= 0xC0 && cp <= 0xFF) {
            if (cp == 0xC6) rep = "AE"; else if (cp == 0xE6) rep = "ae"; else if (cp == 0xDF) rep = "ss";
            else if (cp == 0xDE || cp == 0xFE) rep = "TH";
            else tmp[0] = LATIN1_FOLD[cp - 0xC0];
        } else switch (cp) {
            case 0xA9: case 0xAE: case 0x2122: rep = ""; break;
            case 0x2018: case 0x2019: case 0x201B: case 0x2032: tmp[0] = '\''; break;
            case 0x201C: case 0x201D: tmp[0] = '"'; break;
            case 0x2013: case 0x2014: case 0x2212: tmp[0] = '-'; break;
            case 0x2026: rep = "..."; break;
            default: tmp[0] = '?'; break;
        }
        for (const char* p = rep; *p; p++) {
            if (*p == ' ' && last_space) continue;
            if (*p == '?' && last_q) continue;
            if (o + 1 < n) out[o++] = *p;
            last_space = *p == ' ';
            last_q = *p == '?';
        }
    }
    while (o > 0 && out[o - 1] == ' ') o--;
    out[o] = 0;
    bool alnum = false;
    for (size_t k = 0; k < o; k++) if (isalnum((unsigned char)out[k])) alnum = true;
    if (!alnum && o > 0) snprintf(out, n, "(outro alfabeto)");
}

// ---------------------------------------------------------------- JSON
static void put_utf8(char* t, size_t* o, size_t cap, unsigned cp)
{
    char b[4]; int l;
    if (cp < 0x80) { b[0] = (char)cp; l = 1; }
    else if (cp < 0x800) { b[0] = (char)(0xC0 | (cp >> 6)); b[1] = (char)(0x80 | (cp & 0x3F)); l = 2; }
    else if (cp < 0x10000) { b[0] = (char)(0xE0 | (cp >> 12)); b[1] = (char)(0x80 | ((cp >> 6) & 0x3F)); b[2] = (char)(0x80 | (cp & 0x3F)); l = 3; }
    else { b[0] = (char)(0xF0 | (cp >> 18)); b[1] = (char)(0x80 | ((cp >> 12) & 0x3F)); b[2] = (char)(0x80 | ((cp >> 6) & 0x3F)); b[3] = (char)(0x80 | (cp & 0x3F)); l = 4; }
    if (*o + (size_t)l + 1 <= cap) { memcpy(t + *o, b, (size_t)l); *o += (size_t)l; }
}

static bool hex4(const char* p, const char* end, unsigned* v)
{
    if (end - p < 4 || !is_hex(p, 4)) return false;
    char b[5] = {p[0], p[1], p[2], p[3], 0};
    *v = (unsigned)strtoul(b, NULL, 16);
    return true;
}

// p = primeiro caractere depois da aspa de abertura. Retorna ponteiro depois da aspa de fechamento.
static const char* json_read_string(const char* p, const char* end, char* t, size_t cap)
{
    size_t o = 0;
    while (p < end) {
        char c = *p++;
        if (c == '"') { t[o] = 0; return p; }
        if (c == '\\') {
            if (p >= end) return NULL;
            char e = *p++;
            switch (e) {
                case 'n': case 'r': case 't': case 'b': case 'f': c = ' '; break;
                case 'u': {
                    unsigned cp;
                    if (!hex4(p, end, &cp)) return NULL;
                    p += 4;
                    if (cp >= 0xD800 && cp <= 0xDBFF && end - p >= 6 && p[0] == '\\' && p[1] == 'u') {
                        unsigned lo;
                        if (hex4(p + 2, end, &lo) && lo >= 0xDC00 && lo <= 0xDFFF) {
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                            p += 6;
                        }
                    }
                    put_utf8(t, &o, cap, cp);
                    continue;
                }
                default: c = e; break;   // \" \\ \/
            }
        }
        if (o + 1 < cap) t[o++] = c;
    }
    return NULL;
}

bool names_json_string(const char* json, size_t len, const char* key, char* out, size_t n)
{
    const char* p = json; const char* end = json + len;
    char tmp[1024];
    while (p < end) {
        if (*p != '"') { p++; continue; }
        const char* q = json_read_string(p + 1, end, tmp, sizeof tmp);
        if (!q) return false;
        const char* r = q;
        while (r < end && isspace((unsigned char)*r)) r++;
        if (r < end && *r == ':' && strcmp(tmp, key) == 0) {
            r++;
            while (r < end && isspace((unsigned char)*r)) r++;
            if (r >= end || *r != '"' || !json_read_string(r + 1, end, tmp, sizeof tmp)) return false;
            names_fold(tmp, out, n);
            return out[0] != 0;
        }
        p = q;
    }
    return false;
}

// ---------------------------------------------------------------- cache
typedef struct { uint64_t tid; int st; long when; char name[NAME_LEN]; } NC;
static NC* g_nc = NULL;
static int g_nn = 0, g_cn = 0;

void names_cache_clear(void) { free(g_nc); g_nc = NULL; g_nn = g_cn = 0; }

static NC* nc_find(uint64_t tid)
{
    for (int i = 0; i < g_nn; i++) if (g_nc[i].tid == tid) return &g_nc[i];
    return NULL;
}

void names_cache_put(uint64_t tid, NameStatus st, const char* name, long now)
{
    NC* e = nc_find(tid);
    if (!e) {
        if (g_nn == g_cn) {
            int nc = g_cn ? g_cn * 2 : 64;
            NC* p = realloc(g_nc, (size_t)nc * sizeof *p);
            if (!p) return;
            g_nc = p; g_cn = nc;
        }
        e = &g_nc[g_nn++];
        memset(e, 0, sizeof *e);
        e->tid = tid;
    }
    e->st = (int)st;
    e->when = now;
    snprintf(e->name, sizeof e->name, "%s", st == NAME_OK && name ? name : "");
}

NameStatus names_cache_get(uint64_t tid, long now, long retry_secs, char* out, size_t n)
{
    NC* e = nc_find(tid);
    if (!e) return NAME_UNKNOWN;
    if (e->st == NAME_OK) { snprintf(out, n, "%s", e->name); return NAME_OK; }
    if (e->st == NAME_NOTFOUND && now - e->when <= retry_secs) return NAME_NOTFOUND;
    return NAME_UNKNOWN;
}

int names_cache_load(const char* path)
{
    FILE* f = fopen(path, "r");
    if (!f) return -1;
    char line[256];
    while (fgets(line, sizeof line, f)) {
        unsigned long long tid; char st[4]; long when; char name[NAME_LEN] = "";
        int r = sscanf(line, "%16llx\t%3s\t%ld\t%63[^\r\n]", &tid, st, &when, name);
        if (r < 3) continue;
        if (strcmp(st, "ok") == 0 && name[0]) names_cache_put(tid, NAME_OK, name, when);
        else if (strcmp(st, "nf") == 0) names_cache_put(tid, NAME_NOTFOUND, NULL, when);
    }
    fclose(f);
    return 0;
}

int names_cache_save(const char* path)
{
    FILE* f = fopen(path, "w");
    if (!f) return -1;
    for (int i = 0; i < g_nn; i++)
        fprintf(f, "%016" PRIX64 "\t%s\t%ld\t%s\n", g_nc[i].tid, g_nc[i].st == NAME_OK ? "ok" : "nf", g_nc[i].when, g_nc[i].name);
    return fclose(f) == 0 ? 0 : -1;
}

// ---------------------------------------------------------------- varredura em fluxo do titledb
// Entradas ficam em profundidade 2 (objeto {nsuId: {...}} ou lista [{...}]). Em cada uma guarda "id" e "name".
int names_scan_titledb(const char* path, const uint64_t* tids, int nt, char (*names)[NAME_LEN], bool* found)
{
    FILE* f = fopen(path, "rb");
    if (!f) return -1;
    char* buf = malloc(NAMES_CHUNK);
    if (!buf) { fclose(f); return -1; }
    for (int i = 0; i < nt; i++) found[i] = false;

    int depth = 0, nfound = 0;
    bool in_str = false, esc = false, have_colon = false;
    char raw[1024], dec[1024], key[40] = "", ent_id[40] = "", ent_name[512] = "";
    size_t rl = 0;
    size_t got;
    while (nfound < nt && (got = fread(buf, 1, NAMES_CHUNK, f)) > 0) {
        for (size_t k = 0; k < got && nfound < nt; k++) {
            char c = buf[k];
            if (in_str) {
                if (esc) { if (rl < sizeof raw - 2) raw[rl++] = c; esc = false; }
                else if (c == '\\') { if (rl < sizeof raw - 2) raw[rl++] = c; esc = true; }
                else if (c != '"') { if (rl < sizeof raw - 2) raw[rl++] = c; }
                else {
                    in_str = false;
                    raw[rl] = '"';
                    if (have_colon) {
                        if (depth == 2 && (strcmp(key, "id") == 0 || strcmp(key, "name") == 0) &&
                            json_read_string(raw, raw + rl + 1, dec, sizeof dec)) {
                            if (strcmp(key, "id") == 0) snprintf(ent_id, sizeof ent_id, "%.*s", (int)sizeof ent_id - 1, dec);
                            else snprintf(ent_name, sizeof ent_name, "%.*s", (int)sizeof ent_name - 1, dec);
                        }
                        have_colon = false;
                    } else if (json_read_string(raw, raw + rl + 1, dec, sizeof dec)) {
                        snprintf(key, sizeof key, "%.*s", (int)sizeof key - 1, dec);
                    }
                }
                continue;
            }
            switch (c) {
                case '"': in_str = true; esc = false; rl = 0; break;
                case '{': case '[':
                    depth++; have_colon = false;
                    if (depth == 2) { ent_id[0] = 0; ent_name[0] = 0; }
                    break;
                case '}': case ']':
                    if (depth == 2 && c == '}' && strlen(ent_id) == 16 && is_hex(ent_id, 16) && ent_name[0]) {
                        uint64_t tid = strtoull(ent_id, NULL, 16);
                        for (int i = 0; i < nt; i++)
                            if (!found[i] && tids[i] == tid) {
                                names_fold(ent_name, names[i], NAME_LEN);
                                found[i] = true; nfound++;
                            }
                    }
                    if (depth > 0) depth--;
                    have_colon = false;
                    break;
                case ':': have_colon = true; break;
                case ',': have_colon = false; break;
                case ' ': case '\t': case '\r': case '\n': break;
                default: have_colon = false; break;
            }
        }
    }
    free(buf);
    fclose(f);
    return nfound;
}
