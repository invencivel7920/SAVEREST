// restore_saves - homebrew libnx para restaurar backups de saves (formato JKSV_PRONTO)
//
// Le os perfis reais do console, casa cada backup com o perfil pelo UID,
// cria os saves que faltam (a partir da NACP do jogo instalado) e copia os arquivos.
// O modo inicial e SEMPRE leitura/simulacao. So "Restaurar" escreve.
//
// Textos da interface em ASCII de proposito: a fonte do console do libnx
// nao renderiza acentos de forma confiavel.

#include <switch.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <stdbool.h>
#include <inttypes.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <time.h>
#include <sys/stat.h>
#include "common.h"
#include "userbin.h"
#include "names.h"
#include "http.h"

// ---------------------------------------------------------------- configuracao
// (sobrescreviveis com -D nos testes em PC)
#ifndef BACKUP_ROOT
#define BACKUP_ROOT "sdmc:/JKSV_PRONTO"
#endif
#ifndef WORK_DIR
#define WORK_DIR "sdmc:/switch/restore_saves"
#endif
#ifndef SAVE_ROOT
#define SAVE_ROOT "save:/"
#endif

#define LOG_PATH      WORK_DIR "/log.txt"
#define MANIFEST_A    BACKUP_ROOT "/manifest.csv"
#define MANIFEST_B    WORK_DIR "/manifest.csv"
#define CATALOG_PATH  WORK_DIR "/catalog.csv"
#define PENDING_PATH  WORK_DIR "/pending.csv"
#define USERBIN_DIR   WORK_DIR "/userbin_saves"
#define REPORT_PATH   WORK_DIR "/saves_por_perfil.txt"
#define NAMES_PATH    WORK_DIR "/names.tsv"
#define NAMES_CONF    WORK_DIR "/names.conf"
#define TITLEDB_PATH  WORK_DIR "/titledb.json"
#ifndef NAMES_URL_DEFAULT
#define NAMES_URL_DEFAULT "https://api.nlib.cc"
#endif

#define IOBUF_SIZE    (1024 * 1024)   // blocos de 1 MiB
#define MAX_PROFILES  8
#define PAGE_LINES    38

// Valores numericos usados diretamente (iguais aos enums do libnx)
#define SAVE_TYPE_ACCOUNT 1
#define SAVE_TYPE_DEVICE  3
#define SPACE_USER        1

// ---------------------------------------------------------------- tipos
typedef struct {
    AccountUid uid;
    char nick[0x21];
} Profile;

typedef struct {
    char dir[160];      // nome da pasta do backup, ex: "Undertale_user_1A2B3C4D"
    char suffix[9];     // UID8 da pasta (minusculo)
    char full[33];      // UID completo vindo do manifest (se houver)
    bool device;        // save de dispositivo (UID zerado)
    bool has_full;
} Backup;

typedef struct {
    u64  tid;
    char tidhex[17];
    Backup* bk;
    int  nbk, cbk;
    bool installed;
    char name[64];
    s64  user_size, user_journal, dev_size, dev_journal;
    u64  app_id;       // application_id (TitleID) usado em fsOpen/fsCreate/fsDelete
    u64  owner_id;    // save_data_owner_id da NACP (vai em FsSaveDataCreationInfo.owner_id)
    u64  nacp_owner;    // save_data_owner_id da NACP (0 se nao instalado)
    bool from_catalog;  // tamanhos/ids vindos do catalogo do user.bin (jogo nao instalado)
} Title;

typedef struct { char dir[160]; char full[33]; } ManEntry;

typedef enum { MODE_SIM = 0, MODE_REAL = 1 } RunMode;

typedef struct { int created, restored, same, skipped, missing, errors, preseed; u64 bytes; } Summary;

// ---------------------------------------------------------------- estado global
static PadState g_pad;
static bool     g_quit = false;
static bool     g_paging = true;
static int      g_lines = 0;
static FILE*    g_log = NULL;
static char*    g_iobuf = NULL;
static char*    g_iobuf2 = NULL;
static int      g_prog_i = 0, g_prog_n = 0;
static char     g_fail[600];

static CatEntry* g_cat = NULL;
static int      g_ncat = 0;
static const char* const KEY_PATHS[] = { "sdmc:/switch/prod.keys", WORK_DIR "/prod.keys", NULL };

static Profile  g_prof[MAX_PROFILES];
static int      g_nprof = 0;
static Title*   g_titles = NULL;
static int      g_ntitles = 0, g_ctitles = 0;
static ManEntry* g_man = NULL;
static int      g_nman = 0, g_cman = 0;

static bool     g_overwrite = false;  // false = pula save que ja tem arquivos
static int      g_owner_mode = 0;     // 0 = NACP, 1 = TitleID, 2 = zero

static const char* OWNER_NAMES[3] = { "NACP (save_data_owner_id)", "TitleID", "zero" };

// ---------------------------------------------------------------- saida / entrada
static void logmsg(const char* fmt, ...)
{
    if (!g_log) return;
    va_list ap; va_start(ap, fmt); vfprintf(g_log, fmt, ap); va_end(ap);
    fflush(g_log);
}

static u64 wait_buttons(u64 mask)
{
    while (appletMainLoop()) {
        padUpdate(&g_pad);
        u64 d = padGetButtonsDown(&g_pad);
        if (d & mask) return d;
        consoleUpdate(NULL);
    }
    g_quit = true;
    return 0;
}

static void pause_page(void)
{
    printf("-- A: continuar --\n");
    consoleUpdate(NULL);
    wait_buttons(HidNpadButton_A);
    consoleClear();
    g_lines = 0;
}

// imprime na tela e grava no log
static void say(const char* fmt, ...)
{
    char buf[640];
    va_list ap; va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);

    if (g_log) { fputs(buf, g_log); fflush(g_log); }
    fputs(buf, stdout);

    for (const char* p = buf; *p; p++) if (*p == '\n') g_lines++;
    if (g_paging && g_lines >= PAGE_LINES) pause_page();
    consoleUpdate(NULL);
}

static bool confirm(const char* msg)
{
    say("%s\n", msg);
    say("ZL+ZR+A confirma | B cancela\n");
    while (appletMainLoop()) {
        padUpdate(&g_pad);
        u64 d = padGetButtonsDown(&g_pad);
        u64 h = padGetButtons(&g_pad);
        if (d & HidNpadButton_B) return false;
        if ((d & HidNpadButton_A) && (h & HidNpadButton_ZL) && (h & HidNpadButton_ZR)) return true;
        consoleUpdate(NULL);
    }
    g_quit = true;
    return false;
}

// ---------------------------------------------------------------- utilitarios
static void rc_text(Result rc, char* out, size_t n)
{
    snprintf(out, n, "rc=0x%X (mod %u desc %u)", (unsigned)rc, (unsigned)R_MODULE(rc), (unsigned)R_DESCRIPTION(rc));
}

// ---------------------------------------------------------------- arvore de arquivos
static int tree_stats(const char* dir, u64* files, u64* dirs, u64* bytes, int depth)
{
    if (depth > 32) return -1;
    DIR* d = opendir(dir);
    if (!d) return -1;
    int rc = 0;
    struct dirent* e;
    char p[512];
    while ((e = readdir(d)) != NULL) {
        if (is_dot(e->d_name)) continue;
        struct stat st;
        if (!join(p, sizeof p, dir, e->d_name) || stat(p, &st) != 0) { rc = -1; break; }
        if (S_ISDIR(st.st_mode)) {
            (*dirs)++;
            if (tree_stats(p, files, dirs, bytes, depth + 1) != 0) { rc = -1; break; }
        } else {
            (*files)++;
            *bytes += (u64)st.st_size;
        }
    }
    closedir(d);
    return rc;
}

static bool copy_file(const char* src, const char* dst)
{
    FILE* in = fopen(src, "rb");
    if (!in) { snprintf(g_fail, sizeof g_fail, "abrir origem %s (errno %d)", src, errno); return false; }
    FILE* out = fopen(dst, "wb");
    if (!out) { snprintf(g_fail, sizeof g_fail, "criar destino %s (errno %d)", dst, errno); fclose(in); return false; }
    bool ok = true;
    size_t n;
    while ((n = fread(g_iobuf, 1, IOBUF_SIZE, in)) > 0) {
        if (fwrite(g_iobuf, 1, n, out) != n) {
            snprintf(g_fail, sizeof g_fail, "escrever %s (errno %d)", dst, errno);
            ok = false;
            break;
        }
        if (g_quit) { snprintf(g_fail, sizeof g_fail, "interrompido"); ok = false; break; }
    }
    if (ok && ferror(in)) { snprintf(g_fail, sizeof g_fail, "ler %s (errno %d)", src, errno); ok = false; }
    if (fclose(out) != 0 && ok) { snprintf(g_fail, sizeof g_fail, "fechar %s (errno %d)", dst, errno); ok = false; }
    fclose(in);
    if (!ok) remove(dst);
    return ok;
}

static bool copy_tree(const char* src, const char* dst, int depth)
{
    if (depth > 32) { snprintf(g_fail, sizeof g_fail, "profundidade excedida em %s", src); return false; }
    DIR* d = opendir(src);
    if (!d) { snprintf(g_fail, sizeof g_fail, "abrir pasta %s (errno %d)", src, errno); return false; }
    bool ok = true;
    struct dirent* e;
    char s[512], t[512];
    while (ok && (e = readdir(d)) != NULL) {
        if (g_quit) { ok = false; break; }
        if (is_dot(e->d_name)) continue;
        struct stat st;
        if (!join(s, sizeof s, src, e->d_name) || !join(t, sizeof t, dst, e->d_name)) {
            snprintf(g_fail, sizeof g_fail, "caminho longo demais em %s", src);
            ok = false; break;
        }
        if (stat(s, &st) != 0) { snprintf(g_fail, sizeof g_fail, "stat %s (errno %d)", s, errno); ok = false; break; }
        if (S_ISDIR(st.st_mode)) {
            if (mkdir(t, 0777) != 0 && errno != EEXIST) {
                snprintf(g_fail, sizeof g_fail, "mkdir %s (errno %d)", t, errno);
                ok = false; break;
            }
            ok = copy_tree(s, t, depth + 1);
        } else {
            ok = copy_file(s, t);
        }
    }
    closedir(d);
    return ok;
}

static bool dir_nonempty(const char* dir)
{
    DIR* d = opendir(dir);
    if (!d) return false;
    bool any = false;
    struct dirent* e;
    while ((e = readdir(d)) != NULL) {
        if (!is_dot(e->d_name)) { any = true; break; }
    }
    closedir(d);
    return any;
}


// cria todas as pastas de um caminho (ignora erros intermediarios)
static bool mkdirs(const char* path)
{
    char tmp[512];
    if (snprintf(tmp, sizeof tmp, "%s", path) >= (int)sizeof tmp) return false;
    for (char* p = tmp + 1; *p; p++) {
        if (*p == '/' && p[-1] != ':' && p[-1] != '/') {
            *p = 0;
            if (mkdir(tmp, 0777) != 0 && errno != EEXIST) return false;
            *p = '/';
        }
    }
    return mkdir(tmp, 0777) == 0 || errno == EEXIST;
}

static bool files_equal(const char* a, const char* b)
{
    struct stat sa, sb;
    if (stat(a, &sa) != 0 || stat(b, &sb) != 0 || sa.st_size != sb.st_size) return false;
    FILE* fa = fopen(a, "rb");
    FILE* fb = fopen(b, "rb");
    bool eq = fa && fb;
    while (eq) {
        if (g_quit) { eq = false; break; }
        size_t na = fread(g_iobuf, 1, IOBUF_SIZE, fa);
        size_t nb = fread(g_iobuf2, 1, IOBUF_SIZE, fb);
        if (na != nb || memcmp(g_iobuf, g_iobuf2, na) != 0) eq = false;
        else if (na == 0) break;
    }
    if (fa) fclose(fa);
    if (fb) fclose(fb);
    return eq;
}

// Verdadeiro se TODO arquivo de src existe em dst com o mesmo tamanho (deep = tambem o mesmo conteudo).
// Arquivos extras em dst sao permitidos.
static bool tree_contains(const char* src, const char* dst, bool deep, int depth)
{
    if (depth > 32) return false;
    DIR* d = opendir(src);
    if (!d) return false;
    bool ok = true;
    struct dirent* e;
    char s[512], t[512];
    while (ok && (e = readdir(d)) != NULL) {
        if (g_quit) { ok = false; break; }
        if (is_dot(e->d_name)) continue;
        struct stat ss, st;
        if (!join(s, sizeof s, src, e->d_name) || !join(t, sizeof t, dst, e->d_name) ||
            stat(s, &ss) != 0 || stat(t, &st) != 0) { ok = false; break; }
        if (S_ISDIR(ss.st_mode)) {
            ok = S_ISDIR(st.st_mode) && tree_contains(s, t, deep, depth + 1);
        } else if (S_ISDIR(st.st_mode) || ss.st_size != st.st_size) {
            ok = false;
        } else if (deep) {
            ok = files_equal(s, t);
        }
    }
    closedir(d);
    return ok;
}

// ---------------------------------------------------------------- manifest.csv
// Leitor tolerante: em cada linha procura um campo com 32 hex (UID completo) e um
// campo/caminho contendo "<Nome>_user_<UID8>" (pasta do backup). Nao depende das colunas.
static void man_add(const char* dir, const char* full)
{
    if (g_nman == g_cman) {
        int nc = g_cman ? g_cman * 2 : 256;
        ManEntry* p = realloc(g_man, (size_t)nc * sizeof *p);
        if (!p) return;
        g_man = p; g_cman = nc;
    }
    snprintf(g_man[g_nman].dir, sizeof g_man[0].dir, "%s", dir);
    snprintf(g_man[g_nman].full, sizeof g_man[0].full, "%s", full);
    g_nman++;
}

static bool extract_backup_dir(const char* field, char* out, size_t n)
{
    const char* m = strstr(field, "_user_");
    if (!m) return false;
    const char* start = m;
    while (start > field && start[-1] != '/' && start[-1] != '\\') start--;
    const char* end = m + 6;
    while (*end && *end != '/' && *end != '\\') end++;
    size_t len = (size_t)(end - start);
    if (len == 0 || len >= n) return false;
    memcpy(out, start, len);
    out[len] = 0;
    return true;
}

static void load_manifest(void)
{
    const char* paths[2] = { MANIFEST_A, MANIFEST_B };
    FILE* f = NULL;
    for (int i = 0; i < 2 && !f; i++) f = fopen(paths[i], "r");
    if (!f) return;

    char line[2048];
    while (fgets(line, sizeof line, f)) {
        char dir[160] = "", full[33] = "";
        char* save = NULL;
        for (char* tok = strtok_r(line, ",;\t\r\n", &save); tok; tok = strtok_r(NULL, ",;\t\r\n", &save)) {
            while (*tok == ' ' || *tok == '"') tok++;
            size_t l = strlen(tok);
            while (l > 0 && (tok[l - 1] == ' ' || tok[l - 1] == '"')) tok[--l] = 0;
            if (l == 32 && is_hex(tok, 32)) {
                snprintf(full, sizeof full, "%s", tok);
                lower(full);
            } else if (!dir[0]) {
                extract_backup_dir(tok, dir, sizeof dir);
            }
        }
        if (dir[0] && full[0]) man_add(dir, full);
    }
    fclose(f);
}

static const char* man_lookup(const char* dir)
{
    for (int i = 0; i < g_nman; i++)
        if (strcmp(g_man[i].dir, dir) == 0) return g_man[i].full;
    return NULL;
}

// ---------------------------------------------------------------- backups no SD
static Title* title_get(u64 tid)
{
    for (int i = 0; i < g_ntitles; i++) if (g_titles[i].tid == tid) return &g_titles[i];
    if (g_ntitles == g_ctitles) {
        int nc = g_ctitles ? g_ctitles * 2 : 64;
        Title* p = realloc(g_titles, (size_t)nc * sizeof *p);
        if (!p) return NULL;
        g_titles = p; g_ctitles = nc;
    }
    Title* t = &g_titles[g_ntitles++];
    memset(t, 0, sizeof *t);
    t->tid = tid;
    snprintf(t->tidhex, sizeof t->tidhex, "%016" PRIx64, tid);
    return t;
}

static bool title_add_backup(Title* t, const Backup* b)
{
    if (t->nbk == t->cbk) {
        int nc = t->cbk ? t->cbk * 2 : 4;
        Backup* p = realloc(t->bk, (size_t)nc * sizeof *p);
        if (!p) return false;
        t->bk = p; t->cbk = nc;
    }
    t->bk[t->nbk++] = *b;
    return true;
}

static int cmp_title(const void* a, const void* b)
{
    u64 x = ((const Title*)a)->tid, y = ((const Title*)b)->tid;
    return x < y ? -1 : (x > y);
}

static int scan_backups(void)
{
    DIR* d = opendir(BACKUP_ROOT);
    if (!d) return -1;
    struct dirent* e;
    while ((e = readdir(d)) != NULL) {
        if (strlen(e->d_name) != 16 || !is_hex(e->d_name, 16)) continue;
        char tp[512];
        struct stat st;
        if (!join(tp, sizeof tp, BACKUP_ROOT, e->d_name) || stat(tp, &st) != 0 || !S_ISDIR(st.st_mode)) continue;

        u64 tid = strtoull(e->d_name, NULL, 16);
        DIR* d2 = opendir(tp);
        if (!d2) continue;
        struct dirent* e2;
        while ((e2 = readdir(d2)) != NULL) {
            if (is_dot(e2->d_name) || strlen(e2->d_name) >= sizeof(((Backup*)0)->dir)) continue;
            // ultimo "_user_" seguido de exatamente 8 hex
            const char* last = NULL;
            for (const char* p = strstr(e2->d_name, "_user_"); p; p = strstr(p + 1, "_user_")) last = p;
            if (!last || strlen(last + 6) != 8 || !is_hex(last + 6, 8)) continue;

            char bp[512];
            if (!join(bp, sizeof bp, tp, e2->d_name) || stat(bp, &st) != 0 || !S_ISDIR(st.st_mode)) continue;

            Backup b;
            memset(&b, 0, sizeof b);
            snprintf(b.dir, sizeof b.dir, "%s", e2->d_name);
            memcpy(b.suffix, last + 6, 8);
            b.suffix[8] = 0;
            lower(b.suffix);
            b.device = strcmp(b.suffix, "00000000") == 0;

            const char* full = man_lookup(b.dir);
            if (full) {
                snprintf(b.full, sizeof b.full, "%s", full);
                b.has_full = true;
                static const char zeros[33] = "00000000000000000000000000000000";
                if (strcmp(b.full, zeros) == 0) b.device = true;
            }

            Title* t = title_get(tid);
            if (!t || !title_add_backup(t, &b)) { closedir(d2); closedir(d); return -2; }
        }
        closedir(d2);
    }
    closedir(d);
    qsort(g_titles, (size_t)g_ntitles, sizeof *g_titles, cmp_title);
    return 0;
}

// ---------------------------------------------------------------- perfis e casamento por UID
static void uid_full_repr(const AccountUid* u, int r, char out[33])
{
    const u8* b = (const u8*)u;
    switch (r) {
        case 0: // 16 bytes em ordem de memoria
            for (int i = 0; i < 16; i++) snprintf(out + i * 2, 3, "%02x", b[i]);
            break;
        case 1: // uid[0] depois uid[1], cada um em hex big-endian
            snprintf(out, 33, "%016" PRIx64 "%016" PRIx64, (u64)u->uid[0], (u64)u->uid[1]);
            break;
        default: // uid[1] depois uid[0]
            snprintf(out, 33, "%016" PRIx64 "%016" PRIx64, (u64)u->uid[1], (u64)u->uid[0]);
            break;
    }
}

static void uid_suffix_cand(const AccountUid* u, int r, char out[9])
{
    char f[33];
    if (r == 3) { uid_full_repr(u, 2, f); memcpy(out, f, 8); out[8] = 0; return; }
    if (r == 2) { uid_full_repr(u, 1, f); memcpy(out, f, 8); out[8] = 0; return; }
    const u8* b = (const u8*)u;
    if (r == 0) { snprintf(out, 9, "%02x%02x%02x%02x", b[0], b[1], b[2], b[3]); return; }
    snprintf(out, 9, "%02x%02x%02x%02x", b[3], b[2], b[1], b[0]);   // r == 1: palavra invertida
}

// retorna indice do perfil, -1 = nenhum, -2 = ambiguo. *how: 0..2 = completo, 10..13 = sufixo
static int match_profile(const Backup* b, int* how)
{
    if (b->has_full) {
        int found = -1, cnt = 0, rule = -1;
        for (int p = 0; p < g_nprof; p++) {
            for (int r = 0; r < 3; r++) {
                char f[33];
                uid_full_repr(&g_prof[p].uid, r, f);
                if (strcmp(b->full, f) == 0) { cnt++; found = p; rule = r; break; }
            }
        }
        if (cnt == 1) { *how = rule; return found; }
        if (cnt > 1) return -2;
        // manifest nao casou com nenhum perfil: cai para o sufixo
    }
    int found = -1, cnt = 0, rule = -1;
    for (int p = 0; p < g_nprof; p++) {
        for (int r = 0; r < 4; r++) {
            char s[9];
            uid_suffix_cand(&g_prof[p].uid, r, s);
            if (strcmp(b->suffix, s) == 0) { cnt++; found = p; rule = r; break; }
        }
    }
    if (cnt == 1) { *how = 10 + rule; return found; }
    if (cnt > 1) return -2;
    return -1;
}

static int load_profiles(void)
{
    AccountUid uids[MAX_PROFILES];
    s32 total = 0;
    memset(uids, 0, sizeof uids);
    Result rc = accountListAllUsers(uids, MAX_PROFILES, &total);
    if (R_FAILED(rc)) return -1;
    g_nprof = 0;
    for (s32 i = 0; i < total && i < MAX_PROFILES; i++) {
        Profile* p = &g_prof[g_nprof++];
        memset(p, 0, sizeof *p);
        p->uid = uids[i];
        snprintf(p->nick, sizeof p->nick, "(sem nome)");
        AccountProfile prof;
        if (R_SUCCEEDED(accountGetProfile(&prof, uids[i]))) {
            AccountProfileBase base;
            memset(&base, 0, sizeof base);
            if (R_SUCCEEDED(accountProfileGet(&prof, NULL, &base))) {
                memcpy(p->nick, base.nickname, 0x20);
                p->nick[0x20] = 0;
            }
            accountProfileClose(&prof);
        }
    }
    return 0;
}


// ---------------------------------------------------------------- catalogo (saves originais do user.bin)
static void catalog_reload(void)
{
    free(g_cat);
    g_cat = NULL; g_ncat = 0;
    cat_load(CATALOG_PATH, &g_cat, &g_ncat);
}

// type 1 = conta, 3 = dispositivo. Para conta: prefere o mesmo UID, senao qualquer (tamanhos iguais entre perfis).
static const CatEntry* catalog_find(u64 tid, bool device, const AccountUid* uid)
{
    const CatEntry* any = NULL;
    for (int i = 0; i < g_ncat; i++) {
        const CatEntry* e = &g_cat[i];
        if (e->tid != tid || e->index != 0) continue;
        if (device) { if (e->type == 3) return e; continue; }
        if (e->type != 1) continue;
        if (uid && memcmp(e->uid, uid, 16) == 0) return e;
        if (!any) any = e;
    }
    return device ? NULL : any;
}

// Ids vem do save original (verdade); tamanhos vem da NACP quando instalado, senao do catalogo.
// IMPORTANTE: para jogo INSTALADO, owner_id e tamanhos vem da NACP (fonte atual).
// O catalogo (user.bin) so preenche o que a NACP nao tem: jogos NAO instalados (seed
// antes da instalacao). Um catalogo nao deve sobrescrever o owner_id da NACP de um
// jogo ja instalado (poderia ser o save antigo, pre-update).
static void apply_catalog(Title* t)
{
    const CatEntry* ca = catalog_find(t->tid, false, NULL);
    const CatEntry* cd = catalog_find(t->tid, true, NULL);
    const CatEntry* c = ca ? ca : cd;
    if (!c) return;
    t->app_id = c->tid;   // sempre TitleID
    if (t->installed) return;   // instalado: manter NACP (owner_id/tamanhos)
    if (ca) { t->user_size = ca->data_size; t->user_journal = ca->journal_size; }
    if (cd) { t->dev_size = cd->data_size; t->dev_journal = cd->journal_size; }
    t->owner_id = c->owner_id;
    t->from_catalog = true;
}

// ---------------------------------------------------------------- NACP dos jogos instalados
static void load_title_info(void)
{
    NsApplicationControlData* buf = malloc(sizeof *buf);
    if (!buf) return;
    for (int i = 0; i < g_ntitles; i++) {
        Title* t = &g_titles[i];
        u64 actual = 0;
        Result rc = nsGetApplicationControlData(NsApplicationControlSource_Storage, t->tid, buf, sizeof *buf, &actual);
        if (R_FAILED(rc) || actual < sizeof(NacpStruct)) { t->installed = false; apply_catalog(t); continue; }
        t->installed = true;
        t->user_size    = buf->nacp.user_account_save_data_size;
        t->user_journal = buf->nacp.user_account_save_data_journal_size;
        t->dev_size     = buf->nacp.device_save_data_size;
        t->dev_journal  = buf->nacp.device_save_data_journal_size;
        t->owner_id     = buf->nacp.save_data_owner_id;
        t->nacp_owner   = t->owner_id;
        // application_id e sempre o TitleID; o owner_id vai separado em CreationInfo.
        // (libnx fsOpen_SaveData/fsCreateSaveDataFileSystem usam application_id = TitleID.)
        t->app_id      = t->tid;
        snprintf(t->name, sizeof t->name, "?");
        for (int l = 0; l < 16; l++) {
            if (buf->nacp.lang[l].name[0]) {
                snprintf(t->name, sizeof t->name, "%.63s", buf->nacp.lang[l].name);
                break;
            }
        }
        apply_catalog(t);
    }
    free(buf);
}

// ---------------------------------------------------------------- criacao / exclusao de saves
static u64 owner_for(const Title* t, int mode)
{
    if (mode == 0) return t->owner_id ? t->owner_id : t->app_id;
    if (mode == 1) return t->tid;
    return 0;
}

static void fill_attr(FsSaveDataAttribute* a, const Title* t, bool device, AccountUid uid)
{
    memset(a, 0, sizeof *a);
    // application_id = TitleID (t->app_id). owner_id e separado (CreationInfo.owner_id).
    // libnx/fs_open_save_data e a referencia CardsNX usam o TitleID aqui, nao o owner_id.
    a->application_id = t->app_id;
    if (!device) a->uid = uid;
    a->save_data_type = device ? SAVE_TYPE_DEVICE : SAVE_TYPE_ACCOUNT;
    a->save_data_index = 0;
}

// Tenta o owner_id escolhido e, se a criacao falhar, os outros dois.
// Uma criacao que falha nao deixa nada para tras, entao repetir e seguro.
static Result create_save_try(const Title* t, bool device, AccountUid uid, s64 size, s64 journal, int* used_mode)
{
    FsSaveDataAttribute attr;
    fill_attr(&attr, t, device, uid);

    Result rc = 0;
    for (int k = 0; k < 3; k++) {
        int mode = (g_owner_mode + k) % 3;
        FsSaveDataCreationInfo ci;
        memset(&ci, 0, sizeof ci);
        ci.save_data_size = size;
        ci.journal_size = journal;
        ci.available_size = 0x4000;
        ci.owner_id = owner_for(t, mode);
        ci.flags = 0;
        ci.save_data_space_id = SPACE_USER;

        FsSaveDataMetaInfo meta;
        memset(&meta, 0, sizeof meta);
        meta.size = 0x40060;
        meta.type = 1;   // Thumbnail; referencia CardsNX (aplica a todos exceto bcat; nao criamos bcat)

        rc = fsCreateSaveDataFileSystem(&attr, &ci, &meta);
        if (R_SUCCEEDED(rc)) { *used_mode = mode; return 0; }
        char rt[64];
        rc_text(rc, rt, sizeof rt);
        say("    criar com owner=%s falhou: %s\n", OWNER_NAMES[mode], rt);
    }
    return rc;
}

static Result delete_save(const Title* t, bool device, AccountUid uid)
{
    FsSaveDataAttribute attr;
    fill_attr(&attr, t, device, uid);
    return fsDeleteSaveDataFileSystemBySaveDataAttribute(SPACE_USER, &attr);
}

// ---------------------------------------------------------------- pendentes
// Saves criados antes de o jogo estar instalado. Ficam registrados em pending.csv para
// conferir depois, quando o jogo existir e a NACP puder ser comparada.
typedef struct { u64 tid; u8 uid[16]; u8 type; u64 app_id, owner_id; s64 size, journal; long long when; } PendRec;

static Title* title_find(u64 tid)
{
    for (int i = 0; i < g_ntitles; i++) if (g_titles[i].tid == tid) return &g_titles[i];
    return NULL;
}

// ---------------------------------------------------------------- nomes dos jogos
// Ordem: NACP (instalado) > pesquisa (names.tsv) > prefixo da pasta do backup > "(sem nome)"
#define NF_RETRY_SECS (7L * 24 * 3600)

static bool cache_name(u64 tid, char* out, size_t n)
{
    return names_cache_get(tid, (long)time(NULL), NF_RETRY_SECS, out, n) == NAME_OK;
}

static void backup_prefix_name(const Title* t, char* out, size_t n)
{
    if (t && t->nbk > 0) {
        const char* d = t->bk[0].dir;
        const char* last = NULL;
        for (const char* p = strstr(d, "_user_"); p; p = strstr(p + 1, "_user_")) last = p;
        if (last && last > d) { snprintf(out, n, "%.*s", (int)(last - d), d); return; }
    }
    snprintf(out, n, "(sem nome)");
}

static void title_display_name(const Title* t, char* out, size_t n)
{
    if (t->installed) { snprintf(out, n, "%s", t->name); return; }
    if (cache_name(t->tid, out, n)) return;
    backup_prefix_name(t, out, n);
}

static void pending_add(const Title* t, bool device, const AccountUid* uid, u64 owner_used, s64 size, s64 journal)
{
    FILE* f = fopen(PENDING_PATH, "a");
    if (!f) return;
    char u[33];
    const u8* ub = (const u8*)uid;
    for (int k = 0; k < 16; k++) snprintf(u + k * 2, 3, "%02x", device ? 0 : ub[k]);
    // coluna 4 = application_id (TitleID); coluna 5 = owner usado na criacao.
    fprintf(f, "%016" PRIx64 ",%s,%d,%016" PRIx64 ",%016" PRIx64 ",%" PRId64 ",%" PRId64 ",%lld\n",
            t->tid, u, device ? 3 : 1, t->app_id, owner_used, (int64_t)size, (int64_t)journal, (long long)time(NULL));
    fclose(f);
}

static int pending_load(PendRec** out)
{
    *out = NULL;
    FILE* f = fopen(PENDING_PATH, "r");
    if (!f) return 0;
    int cap = 32, n = 0;
    PendRec* a = calloc((size_t)cap, sizeof *a);
    char line[512];
    while (a && fgets(line, sizeof line, f)) {
        char uid[40]; unsigned type; u64 tid, app_id, own; int64_t sz, jn; long long when;
        if (sscanf(line, "%16" SCNx64 ",%32[0-9a-fA-F],%u,%16" SCNx64 ",%16" SCNx64 ",%" SCNd64 ",%" SCNd64 ",%lld",
                   &tid, uid, &type, &app_id, &own, &sz, &jn, &when) != 8 || strlen(uid) != 32) continue;
        if (n == cap) {
            cap *= 2;
            PendRec* p = realloc(a, (size_t)cap * sizeof *a);
            if (!p) break;
            a = p;
        }
        PendRec* r = &a[n++];
        memset(r, 0, sizeof *r);
        r->tid = tid; r->type = (u8)type; r->app_id = app_id; r->owner_id = own; r->size = sz; r->journal = jn; r->when = when;
        for (int k = 0; k < 16; k++) { unsigned x; sscanf(uid + k * 2, "%2x", &x); r->uid[k] = (u8)x; }
    }
    fclose(f);
    if (!a) return 0;
    *out = a;
    return n;
}

// 1 = aguardando instalacao | 0 = confere | 2 = atencao
static int pending_status(const PendRec* r, const Title* t, char* msg, size_t n)
{
    if (!t || !t->installed) { snprintf(msg, n, "aguardando a instalacao do jogo"); return 1; }
    if (t->nacp_owner && t->nacp_owner != r->owner_id) {
        snprintf(msg, n, "owner usado %016" PRIx64 ", a NACP pede %016" PRIx64 ": o jogo pode nao ver este save",
                 r->owner_id, t->nacp_owner);
        return 2;
    }
    s64 want = r->type == 3 ? t->dev_size : t->user_size;
    if (want > r->size) {
        snprintf(msg, n, "a NACP pede save maior (%" PRId64 " KiB; criado com %" PRId64 " KiB). Se o jogo reclamar, apague e restaure de novo",
                 (int64_t)(want / 1024), (int64_t)(r->size / 1024));
        return 2;
    }
    snprintf(msg, n, "ids e tamanho conferem com a NACP");
    return 0;
}

// ---------------------------------------------------------------- restauracao de um backup
// Copia de seguranca do save atual antes de sobrescrever: sdmc:/switch/restore_saves/undo/...
static bool make_undo(const Title* t, const Backup* b, char* out, size_t n)
{
    char base[512], path[512];
    int r = snprintf(base, sizeof base, WORK_DIR "/undo/%s/%s_%lld", t->tidhex, b->dir, (long long)time(NULL));
    if (r < 0 || (size_t)r >= sizeof base) return false;
    snprintf(path, sizeof path, "%s", base);
    for (int k = 2; k < 1000; k++) {
        struct stat st;
        if (stat(path, &st) != 0) break;
        r = snprintf(path, sizeof path, "%s_%d", base, k);
        if (r < 0 || (size_t)r >= sizeof path) return false;
    }
    if (!mkdirs(path)) return false;
    if (!copy_tree(SAVE_ROOT, path, 0)) return false;
    snprintf(out, n, "%s", path);
    return true;
}

static void restore_one(const Title* t, const Backup* b, RunMode mode, Summary* sm)
{
    g_prog_i++;
    char tdir[512], src[512];
    if (!join(tdir, sizeof tdir, BACKUP_ROOT, t->tidhex) || !join(src, sizeof src, tdir, b->dir)) {
        say("  [erro ] %s: caminho longo demais\n", b->dir);
        sm->errors++;
        return;
    }

    AccountUid uid;
    memset(&uid, 0, sizeof uid);
    const char* who = "dispositivo";
    if (!b->device) {
        int how = 0;
        int p = match_profile(b, &how);
        if (p == -1) { say("  [pula ] %s: nenhum perfil casa\n", b->dir); sm->skipped++; return; }
        if (p == -2) { say("  [pula ] %s: casa com mais de um perfil\n", b->dir); sm->skipped++; return; }
        uid = g_prof[p].uid;
        who = g_prof[p].nick;
    }

    s64 size    = b->device ? t->dev_size : t->user_size;
    s64 journal = b->device ? t->dev_journal : t->user_journal;
    if (size <= 0) {
        say("  [pula ] %s: %s save de %s\n", b->dir,
            t->installed ? "o jogo nao declara" : "o catalogo nao tem", b->device ? "dispositivo" : "perfil");
        sm->skipped++;
        return;
    }

    u64 files = 0, dirs = 0, bytes = 0;
    if (tree_stats(src, &files, &dirs, &bytes, 0) != 0) {
        say("  [erro ] %s: nao consegui ler o backup\n", b->dir);
        sm->errors++;
        return;
    }
    if (files == 0) { say("  [pula ] %s: backup vazio\n", b->dir); sm->skipped++; return; }

    sm->bytes += bytes;
    say("  [%d/%d] %s -> %s (%" PRIu64 " arq, %" PRIu64 " KiB)\n", g_prog_i, g_prog_n, b->dir, who, files, bytes / 1024);
    if ((s64)bytes > size)
        say("    AVISO: backup maior que o save da NACP (%" PRId64 " KiB)\n", size / 1024);

    FsFileSystem fs;
    Result rc = b->device ? fsOpen_DeviceSaveData(&fs, t->app_id) : fsOpen_SaveData(&fs, t->app_id, uid);
    bool created = false;

    if (R_FAILED(rc)) {
        // save inexistente
        if (mode == MODE_SIM) {
            say("    [simul] criaria save %" PRId64 "/%" PRId64 " KiB%s e copiaria os arquivos\n", size / 1024, journal / 1024,
                t->installed ? "" : " (pre-instalacao, via catalogo)");
            sm->created++;
            return;
        }
        int used = 0;
        rc = create_save_try(t, b->device, uid, size, journal, &used);
        if (R_FAILED(rc)) {
            char rt[64]; rc_text(rc, rt, sizeof rt);
            say("    [erro ] criar save: %s\n", rt);
            sm->errors++;
            return;
        }
        created = true;
        say("    save criado (owner=%s)\n", OWNER_NAMES[used]);
        if (!t->installed) pending_add(t, b->device, &uid, owner_for(t, used), size, journal);
        rc = b->device ? fsOpen_DeviceSaveData(&fs, t->app_id) : fsOpen_SaveData(&fs, t->app_id, uid);
        if (R_FAILED(rc)) {
            char rt[64]; rc_text(rc, rt, sizeof rt);
            say("    [erro ] abrir save recem criado: %s\n", rt);
            sm->errors++;
            return;
        }
    }

    if (fsdevMountDevice("save", fs) < 0) {
        // fsdev ja fecha o FsFileSystem quando o mount falha; nao fechar de novo (double close).
        say("    [erro ] montar o save\n");
        sm->errors++;
        return;
    }

    char undo[512] = "";
    if (!created) {
        bool has_data = dir_nonempty(SAVE_ROOT);
        if (has_data && tree_contains(src, SAVE_ROOT, true, 0)) {
            fsdevUnmountDevice("save");
            say("    [ok   ] save ja contem este backup (identico)\n");
            sm->same++;
            return;
        }
        if (has_data && !g_overwrite) {
            fsdevUnmountDevice("save");
            say("    [pula ] save ja tem arquivos (modo: pular)\n");
            sm->skipped++;
            return;
        }
        if (mode == MODE_SIM) {
            fsdevUnmountDevice("save");
            say("    [simul] %s\n", has_data ? "sobrescreveria (com copia de seguranca)" : "save existe e esta vazio; copiaria");
            sm->restored++;
            return;
        }
        if (has_data) {
            g_fail[0] = 0;
            if (!make_undo(t, b, undo, sizeof undo)) {
                fsdevUnmountDevice("save");
                say("    [erro ] copia de seguranca falhou, nada foi alterado: %s\n", g_fail);
                sm->errors++;
                return;
            }
            say("    copia de seguranca: %s\n", undo);
        }
    }

    g_fail[0] = 0;
    bool ok = copy_tree(src, SAVE_ROOT, 0);
    if (ok && !tree_contains(src, SAVE_ROOT, false, 0)) {
        snprintf(g_fail, sizeof g_fail, "verificacao: arquivo faltando ou com tamanho diferente");
        ok = false;
    }
    if (ok) {
        rc = fsdevCommitDevice("save");
        if (R_FAILED(rc)) {
            char rt[64]; rc_text(rc, rt, sizeof rt);
            snprintf(g_fail, sizeof g_fail, "commit: %s", rt);
            ok = false;
        }
    }
    fsdevUnmountDevice("save");   // sem commit, o que foi escrito e descartado

    if (!ok) {
        say("    [erro ] %s\n", g_fail);
        if (created) say("    o save criado ficou vazio (apague pelo menu do titulo)\n");
        sm->errors++;
        return;
    }
    say("    [ok   ] %s\n", created ? "save criado e restaurado" : "restaurado e verificado");
    if (created) sm->created++;
    if (created && !t->installed) sm->preseed++;
    sm->restored++;
}

static void restore_indices(const Title* t, const int* idx, int n, RunMode mode, Summary* sm)
{
    if (t->nbk == 0 || n <= 0) return;
    char dn[NAME_LEN];
    title_display_name(t, dn, sizeof dn);
    say("== %s %s%s (%d save(s))\n", t->tidhex, dn,
        t->installed ? "" : (t->from_catalog ? " (nao instalado; usando catalogo)" : " (nao instalado)"), n);
    if (!t->installed && !t->from_catalog) {
        say("  [pula ] jogo nao instalado: %d save(s) ignorado(s)\n", n);
        sm->missing += n;
        g_prog_i += n;
        return;
    }
    for (int k = 0; k < n; k++) {
        restore_one(t, &t->bk[idx[k]], mode, sm);
        if (g_quit) return;
    }
}

static void restore_title(const Title* t, RunMode mode, Summary* sm)
{
    if (t->nbk == 0) return;
    int* idx = malloc((size_t)t->nbk * sizeof *idx);
    if (!idx) { say("  [erro ] sem memoria para a lista de saves\n"); sm->errors++; return; }
    for (int i = 0; i < t->nbk; i++) idx[i] = i;
    restore_indices(t, idx, t->nbk, mode, sm);
    free(idx);
}

static void print_summary(const Summary* s, RunMode mode)
{
    say("\n---- RESUMO (%s) ----\n", mode == MODE_SIM ? "SIMULACAO" : "RESTAURACAO");
    say("%s: %d | restaurados: %d | ja identicos: %d\n", mode == MODE_SIM ? "criariam" : "criados", s->created, s->restored, s->same);
    say("pulados: %d\n", s->skipped);
    if (s->preseed) say("pre-criados para jogos nao instalados: %d (veja \"-\" no menu)\n", s->preseed);
    say("saves de jogo nao instalado/sem catalogo: %d | erros: %d\n", s->missing, s->errors);
    say("backups processados: %" PRIu64 " KiB\n", s->bytes / 1024);
    say("log: %s\n", LOG_PATH);
}

static void log_header(const char* what)
{
    time_t now = time(NULL);
    char ts[64] = "";
    struct tm* tmv = localtime(&now);
    if (tmv) strftime(ts, sizeof ts, "%Y-%m-%d %H:%M:%S", tmv);
    logmsg("\n##### %s | %s | sobrescrever=%s | owner=%s\n", ts, what,
           g_overwrite ? "sim" : "nao", OWNER_NAMES[g_owner_mode]);
}

// ---------------------------------------------------------------- telas
static void screen_diagnostic(void)
{
    consoleClear(); g_lines = 0; g_paging = true;
    log_header("diagnostico");
    say("=== DIAGNOSTICO (somente leitura) ===\n");

    int total = 0, devices = 0;
    for (int i = 0; i < g_ntitles; i++) {
        total += g_titles[i].nbk;
        for (int j = 0; j < g_titles[i].nbk; j++) if (g_titles[i].bk[j].device) devices++;
    }
    say("titulos com backup: %d | backups: %d (dispositivo: %d)\n", g_ntitles, total, devices);
    say("linhas do manifest com UID completo: %d\n\n", g_nman);

    say("Perfis do console: %d\n", g_nprof);
    for (int p = 0; p < g_nprof; p++) {
        char f0[33], f1[33];
        uid_full_repr(&g_prof[p].uid, 0, f0);
        uid_full_repr(&g_prof[p].uid, 1, f1);
        say("[%d] %s\n", p, g_prof[p].nick);
        say("  mem: %s\n  u64: %s\n", f0, f1);

        int cf[3] = {0, 0, 0}, cs[4] = {0, 0, 0, 0};
        for (int i = 0; i < g_ntitles; i++)
            for (int j = 0; j < g_titles[i].nbk; j++) {
                const Backup* b = &g_titles[i].bk[j];
                if (b->device) continue;
                if (b->has_full) {
                    for (int r = 0; r < 3; r++) {
                        char f[33]; uid_full_repr(&g_prof[p].uid, r, f);
                        if (strcmp(b->full, f) == 0) cf[r]++;
                    }
                }
                for (int r = 0; r < 4; r++) {
                    char s[9]; uid_suffix_cand(&g_prof[p].uid, r, s);
                    if (strcmp(b->suffix, s) == 0) cs[r]++;
                }
            }
        say("  manifest: mem=%d u64=%d u64inv=%d\n", cf[0], cf[1], cf[2]);
        say("  sufixo  : mem=%d memrev=%d u64=%d u64inv=%d\n", cs[0], cs[1], cs[2], cs[3]);
    }

    // backups de perfil que nao casam com nenhum perfil
    char orphan[64][9]; int orphan_n[64]; int no = 0;
    int ok = 0, amb = 0, none = 0;
    for (int i = 0; i < g_ntitles; i++)
        for (int j = 0; j < g_titles[i].nbk; j++) {
            const Backup* b = &g_titles[i].bk[j];
            if (b->device) continue;
            int how = 0;
            int m = match_profile(b, &how);
            if (m >= 0) { ok++; continue; }
            if (m == -2) { amb++; continue; }
            none++;
            int k;
            for (k = 0; k < no; k++) if (strcmp(orphan[k], b->suffix) == 0) break;
            if (k == no && no < 64) { memcpy(orphan[no], b->suffix, 9); orphan_n[no] = 0; no++; }
            if (k < 64) orphan_n[k]++;
        }
    say("\nBackups de perfil: casam=%d ambiguos=%d sem perfil=%d\n", ok, amb, none);
    for (int k = 0; k < no; k++) say("  sem perfil: sufixo %s (%d pasta(s))\n", orphan[k], orphan_n[k]);
    if (g_nprof == 0) say("ATENCAO: nenhum perfil lido do console.\n");
    if (none > 0 && ok == 0) say("NENHUM backup casou: os UIDs nao sao os originais. NAO restaure.\n");
    say("\nlog: %s\n", LOG_PATH);
    say("B: voltar\n");
    g_paging = false;
    wait_buttons(HidNpadButton_B | HidNpadButton_A);
}

static void run_title_list(RunMode mode, int only)   // only < 0: todos
{
    consoleClear(); g_lines = 0; g_paging = false;
    log_header(mode == MODE_SIM ? "simulacao" : "restauracao");
    Summary sm = {0};
    g_prog_i = 0; g_prog_n = 0;
    for (int i = 0; i < g_ntitles; i++)
        if (only < 0 || i == only) g_prog_n += (g_titles[i].installed || g_titles[i].from_catalog) ? g_titles[i].nbk : 0;
    for (int i = 0; i < g_ntitles && !g_quit; i++) {
        if (only >= 0 && i != only) continue;
        restore_title(&g_titles[i], mode, &sm);
    }
    print_summary(&sm, mode);
    say("A: voltar\n");
    wait_buttons(HidNpadButton_A | HidNpadButton_B);
}

static void screen_delete(const Title* t)
{
    consoleClear(); g_lines = 0; g_paging = false;
    log_header("apagar saves do titulo");
    say("APAGAR os saves de %s (%s)\n", t->tidhex, t->installed ? t->name : "?");
    say("Apaga o save de cada perfil/dispositivo que tem backup\nneste titulo, INCLUSIVE se ja tinha progresso.\n\n");
    if (!confirm("Isso nao pode ser desfeito.")) { say("cancelado\n"); wait_buttons(HidNpadButton_A | HidNpadButton_B); return; }

    for (int i = 0; i < t->nbk; i++) {
        const Backup* b = &t->bk[i];
        AccountUid uid; memset(&uid, 0, sizeof uid);
        if (!b->device) {
            int how = 0; int p = match_profile(b, &how);
            if (p < 0) { say("  %s: sem perfil, ignorado\n", b->dir); continue; }
            uid = g_prof[p].uid;
        }
        Result rc = delete_save(t, b->device, uid);
        if (R_SUCCEEDED(rc)) say("  %s: save apagado\n", b->dir);
        else { char rt[64]; rc_text(rc, rt, sizeof rt); say("  %s: %s\n", b->dir, rt); }
    }
    say("\nA: voltar\n");
    wait_buttons(HidNpadButton_A | HidNpadButton_B);
}

typedef struct {
    int  idx;
    bool device;
    bool profile_ok;    // casa com exatamente um perfil (dispositivo vale para todos)
    bool ambiguous;     // casa com 2+ perfis
    char who[0x40];
    s64  size;
    bool size_ok;
} BackupInfo;

static void backup_info(const Title* t, int i, BackupInfo* o)
{
    const Backup* b = &t->bk[i];
    memset(o, 0, sizeof *o);
    o->idx = i;
    o->device = b->device;
    o->size = b->device ? t->dev_size : t->user_size;
    o->size_ok = o->size > 0;
    if (b->device) {
        o->profile_ok = true;
        snprintf(o->who, sizeof o->who, "dispositivo");
        return;
    }
    int how = 0;
    int p = match_profile(b, &how);
    if (p >= 0) {
        o->profile_ok = true;
        snprintf(o->who, sizeof o->who, "%s", g_prof[p].nick);
    } else if (p == -2) {
        o->ambiguous = true;
        snprintf(o->who, sizeof o->who, "casa com 2+ perfis");
    } else {
        snprintf(o->who, sizeof o->who, "sem perfil no console");
    }
}

static bool backup_restorable(const Title* t, int i)
{
    BackupInfo o;
    backup_info(t, i, &o);
    return o.profile_ok && o.size_ok;
}

static bool confirm_restore(const char* what)
{
    char msg[600];
    if (g_overwrite)
        snprintf(msg, sizeof msg,
            "Restaurar %s de verdade?\n"
            "Vai SOBRESCREVER saves que ja tem dados.\n"
            "Copia de seguranca e feita antes; se ela falhar, nada muda.", what);
    else
        snprintf(msg, sizeof msg,
            "Restaurar %s de verdade?\n"
            "Saves sem dados serao criados; saves com dados serao pulados (modo pular).", what);
    return confirm(msg);
}

static void run_indices(const Title* t, const int* idx, int n, RunMode mode)
{
    consoleClear(); g_lines = 0; g_paging = false;
    log_header(mode == MODE_SIM ? "simulacao" : "restauracao");
    Summary sm = {0};
    g_prog_i = 0; g_prog_n = n;
    time_t t0 = time(NULL);
    restore_indices(t, idx, n, mode, &sm);
    print_summary(&sm, mode);
    say("tempo: %lld s\n", (long long)(time(NULL) - t0));
    say("A: voltar\n");
    wait_buttons(HidNpadButton_A | HidNpadButton_B);
}

static void screen_pick_backup(const Title* t)
{
    if (t->nbk == 0) return;
    BackupInfo* inf = calloc((size_t)t->nbk, sizeof *inf);
    if (!inf) { say("sem memoria para a lista de saves\n"); wait_buttons(HidNpadButton_A | HidNpadButton_B); return; }
    for (int i = 0; i < t->nbk; i++) backup_info(t, i, &inf[i]);

    int cur = 0, top = 0;
    const int rows = 28;
    while (appletMainLoop() && !g_quit) {
        consoleClear(); g_lines = 0;
        char dn[NAME_LEN];
        title_display_name(t, dn, sizeof dn);
        printf("== %s %s%s | %d save(s)\n\n", t->tidhex, dn, t->installed ? "" : " (nao instalado)", t->nbk);
        if (cur < top) top = cur;
        if (cur >= top + rows) top = cur - rows + 1;
        for (int i = top; i < t->nbk && i < top + rows; i++) {
            const BackupInfo* o = &inf[i];
            char sz[24];
            if (o->size_ok) snprintf(sz, sizeof sz, "%" PRId64 "K", (int64_t)(o->size / 1024));
            else snprintf(sz, sizeof sz, "sem tamanho");
            printf("%c%2d %-24.24s %10s  %s%s\n", i == cur ? '>' : ' ', i + 1, o->who, sz,
                   o->device ? "disp" : (o->profile_ok ? "conta" : "invalido"),
                   o->ambiguous ? " [ambiguo]" : "");
        }
        printf("\n<>: escolher  A: simular este  Y: restaurar este  B: voltar\n");
        consoleUpdate(NULL);
        u64 d = wait_buttons(HidNpadButton_Up | HidNpadButton_Down | HidNpadButton_L | HidNpadButton_R |
                             HidNpadButton_A | HidNpadButton_Y | HidNpadButton_B);
        if (d & HidNpadButton_B) break;
        if (d & HidNpadButton_Up)   cur = (cur + t->nbk - 1) % t->nbk;
        if (d & HidNpadButton_Down) cur = (cur + 1) % t->nbk;
        if (d & HidNpadButton_L)    cur = cur >= 10 ? cur - 10 : 0;
        if (d & HidNpadButton_R)    cur = cur + 10 < t->nbk ? cur + 10 : t->nbk - 1;
        if (d & HidNpadButton_A)    run_indices(t, &cur, 1, MODE_SIM);
        else if (d & HidNpadButton_Y) {
            const BackupInfo* o = &inf[cur];
            if (!o->profile_ok || !o->size_ok) {
                say("Este save nao pode ser restaurado: %s\n",
                    o->size_ok ? o->who : "sem tamanho declarado");
                say("A: continuar\n");
                wait_buttons(HidNpadButton_A | HidNpadButton_B);
                continue;
            }
            char what[300];
            snprintf(what, sizeof what, "este save (%s) de %s", o->who, o->device ? "dispositivo" : "perfil");
            if (confirm_restore(what)) run_indices(t, &cur, 1, MODE_REAL);
        }
    }
    free(inf);
}

static void screen_title_menu(int idx)
{
    const Title* t = &g_titles[idx];
    while (appletMainLoop() && !g_quit) {
        consoleClear(); g_lines = 0;
        char dn[NAME_LEN];
        title_display_name(t, dn, sizeof dn);
        int ok = 0;
        for (int i = 0; i < t->nbk; i++) if (backup_restorable(t, i)) ok++;
        printf("%s\n%s%s | %d backup(s) | %d restoravel(is)\n\n",
               t->tidhex, dn, t->installed ? "" : " (nao instalado)", t->nbk, ok);
        printf("A: simular este titulo\n");
        printf("Y: RESTAURAR este titulo\n");
        printf("L: escolher um save para restaurar\n");
        printf("-: apagar saves deste titulo\n");
        printf("B: voltar\n");
        consoleUpdate(NULL);
        u64 d = wait_buttons(HidNpadButton_A | HidNpadButton_Y | HidNpadButton_L | HidNpadButton_Minus | HidNpadButton_B);
        if (d & HidNpadButton_B) return;
        if (d & HidNpadButton_L) screen_pick_backup(t);
        else if (d & HidNpadButton_A) run_title_list(MODE_SIM, idx);
        else if (d & HidNpadButton_Y) {
            consoleClear(); g_lines = 0; g_paging = false;
            if (confirm_restore("este titulo")) run_title_list(MODE_REAL, idx);
        } else if (d & HidNpadButton_Minus) screen_delete(t);
    }
}

static void screen_pick_title(void)
{
    if (g_ntitles == 0) return;
    int cur = 0, top = 0;
    const int rows = 38;
    while (appletMainLoop() && !g_quit) {
        consoleClear();
        printf("Escolha o titulo  (A: abrir | B: voltar)\n");
        if (cur < top) top = cur;
        if (cur >= top + rows) top = cur - rows + 1;
        for (int i = top; i < g_ntitles && i < top + rows; i++) {
            const Title* t = &g_titles[i];
            char dn[NAME_LEN];
            title_display_name(t, dn, sizeof dn);
            printf("%c%3d %s %-26.26s %d %s\n", i == cur ? '>' : ' ', i + 1, t->tidhex, dn, t->nbk,
                   t->installed ? "" : "(nao inst.)");
        }
        consoleUpdate(NULL);
        u64 d = wait_buttons(HidNpadButton_Up | HidNpadButton_Down | HidNpadButton_L | HidNpadButton_R |
                             HidNpadButton_A | HidNpadButton_B);
        if (d & HidNpadButton_B) return;
        if (d & HidNpadButton_Up)   cur = (cur + g_ntitles - 1) % g_ntitles;
        if (d & HidNpadButton_Down) cur = (cur + 1) % g_ntitles;
        if (d & HidNpadButton_L)    cur = cur >= 10 ? cur - 10 : 0;
        if (d & HidNpadButton_R)    cur = cur + 10 < g_ntitles ? cur + 10 : g_ntitles - 1;
        if (d & HidNpadButton_A)    screen_title_menu(cur);
    }
}



// ---------------------------------------------------------------- saves por perfil (a partir do catalogo)
typedef struct { char name[64]; u64 tid; s64 size; bool installed, has_backup; } PvRow;
typedef struct { bool device, known; int prof; u8 uid[16]; PvRow* rows; int n, with_backup, installed; } PvGrp;
typedef struct { PvGrp* g; int n; } ProfView;

static bool backup_matches_uid(const Backup* b, const AccountUid* u)
{
    if (b->has_full) {
        for (int r = 0; r < 3; r++) {
            char f[33];
            uid_full_repr(u, r, f);
            if (strcmp(b->full, f) == 0) return true;
        }
    }
    for (int r = 0; r < 4; r++) {
        char sfx[9];
        uid_suffix_cand(u, r, sfx);
        if (strcmp(b->suffix, sfx) == 0) return true;
    }
    return false;
}

static bool title_has_backup(const Title* t, const CatEntry* e)
{
    if (!t) return false;
    AccountUid u;
    memcpy(&u, e->uid, 16);
    for (int i = 0; i < t->nbk; i++) {
        const Backup* b = &t->bk[i];
        if (e->type == 3 ? b->device : (!b->device && backup_matches_uid(b, &u))) return true;
    }
    return false;
}

static void resolve_name(u64 tid, NsApplicationControlData* nsbuf, char* out, size_t n, bool* installed)
{
    *installed = false;
    const Title* t = title_find(tid);
    if (t && t->installed) { snprintf(out, n, "%s", t->name); *installed = true; return; }
    if (!t && nsbuf) {
        u64 actual = 0;
        Result rc = nsGetApplicationControlData(NsApplicationControlSource_Storage, tid, nsbuf, sizeof *nsbuf, &actual);
        if (R_SUCCEEDED(rc) && actual >= sizeof(NacpStruct)) {
            *installed = true;
            snprintf(out, n, "?");
            for (int l = 0; l < 16; l++)
                if (nsbuf->nacp.lang[l].name[0]) { snprintf(out, n, "%.63s", nsbuf->nacp.lang[l].name); break; }
            return;
        }
    }
    if (cache_name(tid, out, n)) return;
    backup_prefix_name(t, out, n);
}

typedef struct { int key; u64 tid; int ci; } PvTmp;
static int pv_cmp(const void* a, const void* b)
{
    const PvTmp* x = a; const PvTmp* y = b;
    if (x->key != y->key) return x->key < y->key ? -1 : 1;
    if (x->tid != y->tid) return x->tid < y->tid ? -1 : 1;
    return x->ci < y->ci ? -1 : (x->ci > y->ci);
}

static void pv_free(ProfView* pv)
{
    for (int i = 0; i < pv->n; i++) free(pv->g[i].rows);
    free(pv->g);
    pv->g = NULL; pv->n = 0;
}

// grupos: perfis do console (na ordem), UIDs que nao existem neste console, dispositivo
static bool pv_build(ProfView* pv)
{
    memset(pv, 0, sizeof *pv);
    if (g_ncat == 0) return false;
    PvTmp* tmp = malloc((size_t)g_ncat * sizeof *tmp);
    NsApplicationControlData* nsbuf = malloc(sizeof *nsbuf);
    if (!tmp) { free(nsbuf); return false; }
    u8 unk[64][16];
    int nunk = 0, nt = 0;
    for (int i = 0; i < g_ncat; i++) {
        const CatEntry* e = &g_cat[i];
        if (e->index != 0 || !e->tid || !(e->type == 1 || e->type == 3)) continue;
        int key;
        if (e->type == 3) key = INT_MAX;
        else {
            key = -1;
            for (int p = 0; p < g_nprof; p++) if (memcmp(e->uid, &g_prof[p].uid, 16) == 0) { key = p; break; }
            if (key < 0) {
                int k;
                for (k = 0; k < nunk; k++) if (memcmp(unk[k], e->uid, 16) == 0) break;
                if (k == nunk && nunk < 64) memcpy(unk[nunk++], e->uid, 16);
                key = g_nprof + (k < 64 ? k : 63);
            }
        }
        tmp[nt].key = key; tmp[nt].tid = e->tid; tmp[nt].ci = i; nt++;
    }
    qsort(tmp, (size_t)nt, sizeof *tmp, pv_cmp);

    pv->g = calloc((size_t)(nt ? nt : 1), sizeof *pv->g);
    if (!pv->g) { free(tmp); free(nsbuf); return false; }
    for (int i = 0; i < nt; i++) {
        const CatEntry* e = &g_cat[tmp[i].ci];
        if (i == 0 || tmp[i].key != tmp[i - 1].key) {
            PvGrp* g = &pv->g[pv->n++];
            g->device = e->type == 3;
            g->prof = tmp[i].key < g_nprof ? tmp[i].key : -1;
            g->known = g->prof >= 0;
            memcpy(g->uid, e->uid, 16);
            int cnt = 0;
            for (int j = i; j < nt && tmp[j].key == tmp[i].key; j++) cnt++;
            g->rows = calloc((size_t)cnt, sizeof *g->rows);
            if (!g->rows) { pv_free(pv); free(tmp); free(nsbuf); return false; }
        }
        PvGrp* g = &pv->g[pv->n - 1];
        PvRow* r = &g->rows[g->n++];
        r->tid = e->tid;
        r->size = e->data_size;
        resolve_name(e->tid, nsbuf, r->name, sizeof r->name, &r->installed);
        r->has_backup = title_has_backup(title_find(e->tid), e);
        if (r->installed) g->installed++;
        if (r->has_backup) g->with_backup++;
    }
    free(tmp); free(nsbuf);
    return pv->n > 0;
}

static void pv_header(const PvGrp* g, char* out, size_t n)
{
    char u8s[9];
    snprintf(u8s, sizeof u8s, "%02x%02x%02x%02x", g->uid[0], g->uid[1], g->uid[2], g->uid[3]);
    if (g->device) snprintf(out, n, "Dispositivo (valem para todos os perfis)");
    else if (g->known) snprintf(out, n, "%s  [UID %s]", g_prof[g->prof].nick, u8s);
    else snprintf(out, n, "Perfil que nao existe neste console  [UID %s]", u8s);
}

static void pv_report(const ProfView* pv, const char* path)
{
    FILE* f = fopen(path, "w");
    if (!f) return;
    for (int i = 0; i < pv->n; i++) {
        const PvGrp* g = &pv->g[i];
        char h[160];
        pv_header(g, h, sizeof h);
        fprintf(f, "== %s\n   %d saves | com backup: %d | jogos instalados: %d\n", h, g->n, g->with_backup, g->installed);
        for (int k = 0; k < g->n; k++) {
            const PvRow* r = &g->rows[k];
            fprintf(f, "   %-30s %016" PRIx64 " %7" PRId64 "K  %s  %s\n", r->name, r->tid, (int64_t)(r->size / 1024),
                    r->installed ? "instalado" : "nao instalado", r->has_backup ? "com backup" : "sem backup");
        }
        fprintf(f, "\n");
    }
    fclose(f);
}

// ---------------------------------------------------------------- identificacao de jogos por pesquisa
typedef struct { int total, local, ok, nf, err; bool aborted, no_net; } NameStats;

static void names_base_url(char* url, size_t n)
{
    snprintf(url, n, "%s", NAMES_URL_DEFAULT);
    FILE* f = fopen(NAMES_CONF, "r");
    if (!f) return;
    char line[300];
    while (fgets(line, sizeof line, f)) {
        if (strncmp(line, "url=", 4) != 0) continue;
        char* v = line + 4;
        size_t l = strlen(v);
        while (l && (v[l - 1] == '\n' || v[l - 1] == '\r' || v[l - 1] == ' ' || v[l - 1] == '/')) v[--l] = 0;
        if (l > 8 && (strncmp(v, "https://", 8) == 0 || strncmp(v, "http://", 7) == 0)) snprintf(url, n, "%s", v);
    }
    fclose(f);
}

// 1) titledb.json local (se existir)  2) consulta online, um TitleID por vez. So o TitleID sai do console.
static void online_identify(const u64* tids, int n, long now, NameStats* st)
{
    memset(st, 0, sizeof *st);
    st->total = n;
    if (n <= 0) return;
    bool* found = calloc((size_t)n, sizeof *found);
    char (*nm)[NAME_LEN] = calloc((size_t)n, NAME_LEN);
    if (!found || !nm) { free(found); free(nm); return; }

    struct stat sb;
    if (stat(TITLEDB_PATH, &sb) == 0 && names_scan_titledb(TITLEDB_PATH, tids, n, nm, found) > 0) {
        for (int i = 0; i < n; i++) {
            if (!found[i]) continue;
            names_cache_put(tids[i], NAME_OK, nm[i], now);
            st->local++;
            say("  %016" PRIX64 "  %s  (titledb.json)\n", tids[i], nm[i]);
        }
    }

    int pending = 0;
    for (int i = 0; i < n; i++) if (!found[i]) pending++;
    if (pending) {
        if (!http_available()) {
            st->no_net = true;
            say("  sem suporte a rede nesta compilacao; %d jogo(s) nao pesquisados\n", pending);
        } else {
            char base[300];
            names_base_url(base, sizeof base);
            http_init();
            int idx = 0, consec = 0;
            for (int i = 0; i < n && !g_quit; i++) {
                if (found[i]) continue;
                idx++;
                char url[400], body[1024], err[100] = "", nmx[NAME_LEN];
                long code = 0;
                snprintf(url, sizeof url, "%s/nx/%016" PRIX64 "?fields=name", base, tids[i]);
                body[0] = 0;
                int rc = http_get(url, body, sizeof body, &code, err, sizeof err);
                if (rc == 0 && code == 200) {
                    consec = 0;
                    if (names_json_string(body, strlen(body), "name", nmx, sizeof nmx)) {
                        names_cache_put(tids[i], NAME_OK, nmx, now);
                        st->ok++;
                        say("  [%d/%d] %016" PRIX64 "  %s\n", idx, pending, tids[i], nmx);
                    } else {
                        names_cache_put(tids[i], NAME_NOTFOUND, NULL, now);
                        st->nf++;
                        say("  [%d/%d] %016" PRIX64 "  resposta sem nome\n", idx, pending, tids[i]);
                    }
                } else if (rc == 0 && code == 404) {
                    consec = 0;
                    names_cache_put(tids[i], NAME_NOTFOUND, NULL, now);
                    st->nf++;
                    say("  [%d/%d] %016" PRIX64 "  nao encontrado\n", idx, pending, tids[i]);
                } else {
                    st->err++;
                    consec++;
                    if (rc != 0) say("  [%d/%d] %016" PRIX64 "  erro: %s\n", idx, pending, tids[i], err);
                    else say("  [%d/%d] %016" PRIX64 "  erro: HTTP %ld\n", idx, pending, tids[i], code);
                    if (consec >= 3) {
                        st->aborted = true;
                        say("  3 erros seguidos: sem conexao ou servico fora do ar. Parei.\n");
                        break;
                    }
                }
                svcSleepThread(50000000ULL);   // 50 ms entre consultas
            }
            http_exit();
        }
    }
    names_cache_save(NAMES_PATH);
    free(found); free(nm);
}

// TitleIDs de jogos nao instalados que ainda nao foram pesquisados (ou cuja busca "nao achou" expirou)
static int collect_unresolved(const ProfView* pv, long now, u64** out)
{
    int cap = 0;
    for (int g = 0; g < pv->n; g++) cap += pv->g[g].n;
    u64* t = malloc((size_t)(cap ? cap : 1) * sizeof *t);
    *out = t;
    if (!t) return 0;
    int n = 0;
    for (int g = 0; g < pv->n; g++)
        for (int k = 0; k < pv->g[g].n; k++) {
            const PvRow* r = &pv->g[g].rows[k];
            char tmp[NAME_LEN];
            if (r->installed || names_cache_get(r->tid, now, NF_RETRY_SECS, tmp, sizeof tmp) != NAME_UNKNOWN) continue;
            bool dup = false;
            for (int i = 0; i < n; i++) if (t[i] == r->tid) dup = true;
            if (!dup) t[n++] = r->tid;
        }
    return n;
}

// retorna true se alterou nomes (a tela precisa ser remontada)
static bool identify_games_ui(const ProfView* pv)
{
    long now = (long)time(NULL);
    u64* tids = NULL;
    int n = collect_unresolved(pv, now, &tids);
    consoleClear(); g_lines = 0; g_paging = false;
    if (n == 0) {
        printf("Nada a identificar: todos os jogos ja tem nome ou foram pesquisados\nha menos de 7 dias.\n\nA: voltar\n");
        consoleUpdate(NULL);
        free(tids);
        wait_buttons(HidNpadButton_A | HidNpadButton_B);
        return false;
    }
    struct stat sb;
    bool has_local = stat(TITLEDB_PATH, &sb) == 0;
    char base[300];
    names_base_url(base, sizeof base);
    printf("Identificar %d jogo(s) nao instalado(s)\n\n", n);
    if (has_local) printf("1) arquivo local: titledb.json\n");
    if (http_available()) {
        printf("%s) consulta online: %s\n", has_local ? "2" : "1", base);
        printf("   Sai do console apenas o TitleID de cada jogo.\n");
    } else {
        printf("Este build nao tem suporte a rede; so vale o titledb.json local.\n");
    }
    printf("\nA: pesquisar | B: cancelar\n");
    consoleUpdate(NULL);
    u64 d = wait_buttons(HidNpadButton_A | HidNpadButton_B);
    if (!(d & HidNpadButton_A)) { free(tids); return false; }

    consoleClear(); g_lines = 0;
    log_header("identificar jogos");
    NameStats st;
    online_identify(tids, n, now, &st);
    free(tids);
    say("\nachados: local %d, online %d | nao encontrados: %d | erros: %d\n", st.local, st.ok, st.nf, st.err);
    say("nomes salvos em %s\n\nA: voltar\n", NAMES_PATH);
    wait_buttons(HidNpadButton_A | HidNpadButton_B);
    return true;
}

static void screen_by_profile(void)
{
    ProfView pv;
    consoleClear(); g_lines = 0; g_paging = false;
    if (!pv_build(&pv)) {
        printf("Catalogo vazio. Use ZL para ler o user.bin primeiro.\n\nB: voltar\n");
        consoleUpdate(NULL);
        wait_buttons(HidNpadButton_B | HidNpadButton_A);
        return;
    }
    pv_report(&pv, REPORT_PATH);
    int gi = 0, top = 0;
    const int rows = 33;
    while (appletMainLoop() && !g_quit) {
        const PvGrp* g = &pv.g[gi];
        char h[160];
        pv_header(g, h, sizeof h);
        consoleClear();
        printf("Perfil %d/%d: %s\n", gi + 1, pv.n, h);
        printf("%d saves | com backup: %d | instalados: %d\n", g->n, g->with_backup, g->installed);
        if (!g->device && !g->known) printf("(sem perfil igual no console: nao sera restaurado)\n");
        else printf("\n");
        if (top > g->n - rows) top = g->n > rows ? g->n - rows : 0;
        for (int i = top; i < g->n && i < top + rows; i++) {
            const PvRow* r = &g->rows[i];
            printf("%-26.26s %016" PRIx64 " %6" PRId64 "K %s %s\n", r->name, r->tid, (int64_t)(r->size / 1024),
                   r->installed ? "inst" : "----", r->has_backup ? "bkp" : "---");
        }
        printf("<>: perfil  ^v: rolar  X: identificar jogos (online)  B: voltar\n");
        printf("inst = jogo instalado | bkp = existe backup\n");
        consoleUpdate(NULL);
        u64 d = wait_buttons(HidNpadButton_Left | HidNpadButton_Right | HidNpadButton_L | HidNpadButton_R |
                             HidNpadButton_Up | HidNpadButton_Down | HidNpadButton_X | HidNpadButton_B);
        if (d & HidNpadButton_B) break;
        if (d & HidNpadButton_X) {
            if (identify_games_ui(&pv)) {
                pv_free(&pv);
                if (!pv_build(&pv)) break;
                pv_report(&pv, REPORT_PATH);
                if (gi >= pv.n) gi = pv.n - 1;
                top = 0;
            }
            continue;
        }
        if (d & (HidNpadButton_Left | HidNpadButton_L)) { gi = (gi + pv.n - 1) % pv.n; top = 0; }
        if (d & (HidNpadButton_Right | HidNpadButton_R)) { gi = (gi + 1) % pv.n; top = 0; }
        if ((d & HidNpadButton_Up) && top > 0) top--;
        if ((d & HidNpadButton_Down) && top + rows < g->n) top++;
    }
    pv_free(&pv);
}

// ---------------------------------------------------------------- user.bin e pendentes
static int find_userbin(char out[8][300])
{
    const char* dirs[] = { "sdmc:/", WORK_DIR, "sdmc:/backup", "sdmc:/backups", "sdmc:/NAND", "sdmc:/switch", NULL };
    int n = 0;
    for (int di = 0; dirs[di] && n < 8; di++) {
        DIR* d = opendir(dirs[di]);
        if (!d) continue;
        struct dirent* e;
        while ((e = readdir(d)) != NULL && n < 8) {
            char low[256];
            snprintf(low, sizeof low, "%s", e->d_name);
            lower(low);
            if (!strstr(low, "user")) continue;
            size_t l = strlen(low);
            if (l > 3 && low[l - 3] == '.' && low[l - 2] >= '0' && low[l - 2] <= '9' &&
                low[l - 1] >= '0' && low[l - 1] <= '9' && strcmp(low + l - 3, ".00") != 0) continue;   // so a 1a parte
            char path[300]; struct stat st;
            if (!join(path, sizeof path, dirs[di], e->d_name) || stat(path, &st) != 0 || S_ISDIR(st.st_mode)) continue;
            if (st.st_size < 1024 * 1024) continue;
            bool dup = false;
            for (int k = 0; k < n; k++) if (strcmp(out[k], path) == 0) dup = true;
            if (!dup) snprintf(out[n++], 300, "%s", path);
        }
        closedir(d);
    }
    return n;
}

static int pick_path(char cand[8][300], int n)
{
    int cur = 0;
    while (appletMainLoop() && !g_quit) {
        consoleClear();
        printf("Qual arquivo e o user.bin?  (A: escolher | B: voltar)\n\n");
        for (int i = 0; i < n; i++) printf("%c %s\n", i == cur ? '>' : ' ', cand[i]);
        consoleUpdate(NULL);
        u64 d = wait_buttons(HidNpadButton_Up | HidNpadButton_Down | HidNpadButton_A | HidNpadButton_B);
        if (d & HidNpadButton_B) return -1;
        if (d & HidNpadButton_Up) cur = (cur + n - 1) % n;
        if (d & HidNpadButton_Down) cur = (cur + 1) % n;
        if (d & HidNpadButton_A) return cur;
    }
    return -1;
}

static void extract_all(Vol* v, const CatEntry* es, int ne)
{
    int todo = 0;
    u64 bytes = 0;
    for (int i = 0; i < ne; i++) if ((es[i].type == 1 || es[i].type == 3) && es[i].tid) { todo++; bytes += es[i].file_size; }
    if (todo == 0) { say("Nada para extrair.\n\nA: voltar\n"); wait_buttons(HidNpadButton_A | HidNpadButton_B); return; }

    consoleClear(); g_lines = 0; g_paging = false;
    log_header("extrair containers brutos");
    say("=== EXTRACAO DE CONTAINERS BRUTOS ===\n");
    say("Vai copiar %d container(s), %" PRIu64 " KiB, para %s\n", todo, bytes / 1024, USERBIN_DIR);
    say("Isso escreve no SD. Sao containers brutos (DISF), sem abrir o interior.\n");
    if (!confirm("Continuar a extracao?")) { say("cancelado\n"); wait_buttons(HidNpadButton_A | HidNpadButton_B); return; }

    int ok = 0, bad = 0;
    u64 copied = 0;
    int k = 0;
    for (int i = 0; i < ne && !g_quit; i++) {
        const CatEntry* e = &es[i];
        if (!((e->type == 1 || e->type == 3) && e->tid)) continue;
        k++;
        char tid[17], dir[300], name[160], path[480], err[200];
        snprintf(tid, sizeof tid, "%016" PRIx64, e->tid);
        char u8s[9];
        if (e->type == 3) snprintf(u8s, sizeof u8s, "device");
        else snprintf(u8s, sizeof u8s, "%02x%02x%02x%02x", e->uid[0], e->uid[1], e->uid[2], e->uid[3]);
        snprintf(name, sizeof name, "%s_%s_%016" PRIx64 ".bin", tid, u8s, e->save_id);
        if (!join(dir, sizeof dir, USERBIN_DIR, tid) || !join(path, sizeof path, dir, name) || !mkdirs(dir)) {
            say("[%d/%d] %s: caminho invalido\n", k, todo, name); bad++; continue;
        }
        unsigned crc = 0;
        say("[%d/%d] %s (%" PRIu64 " KiB)\n", k, todo, name, e->file_size / 1024);
        if (ub_extract(v, e, path, &crc, err, sizeof err) == 0) {
            say("    [ok   ] crc32 %08x\n", crc); ok++; copied += e->file_size;
        } else { say("    [erro ] %s\n", err); bad++; }
    }
    say("\n---- RESUMO ----\nextraidos e verificados: %d | erros: %d\n", ok, bad);
    say("bytes copiados: %" PRIu64 " KiB\n", copied / 1024);
    say("pasta: %s\n", USERBIN_DIR);
    say("Sao os containers brutos (DISF). Para abrir os arquivos de dentro deles\nuse o hactool no PC; este app ainda nao le o interior do container.\n");
    say("A: voltar\n");
    wait_buttons(HidNpadButton_A | HidNpadButton_B);
}

static void screen_userbin(void)
{
    consoleClear(); g_lines = 0; g_paging = true;
    log_header("user.bin");
    say("=== user.bin: catalogo e extracao ===\n");
    char cand[8][300];
    int nc = find_userbin(cand);
    if (nc == 0) {
        say("Nao achei o user.bin.\nCopie para o SD com \"user\" no nome, por exemplo\nsdmc:/user.bin (ou user.bin.00, .01, ...).\n\nB: voltar\n");
        g_paging = false;
        wait_buttons(HidNpadButton_B | HidNpadButton_A);
        return;
    }
    int pick = 0;
    if (nc > 1) {
        pick = pick_path(cand, nc);
        if (pick < 0) return;
        consoleClear(); g_lines = 0;
    }
    say("arquivo: %s\n", cand[pick]);

    Vol* v = NULL;
    char info[160] = "", err[200] = "";
    if (ub_open(&v, cand[pick], KEY_PATHS, info, sizeof info, err, sizeof err) != 0) {
        say("ERRO: %s\n", err);
        say("Chaves: sdmc:/switch/prod.keys (do MESMO console do dump).\n\nB: voltar\n");
        g_paging = false;
        wait_buttons(HidNpadButton_B | HidNpadButton_A);
        return;
    }
    say("volume: %s\n", info);

    CatEntry* es = NULL; int ne = 0, total = 0;
    if (ub_scan(v, &es, &ne, &total, err, sizeof err) != 0) {
        say("ERRO: %s\n\nB: voltar\n", err);
        ub_close(v);
        g_paging = false;
        wait_buttons(HidNpadButton_B | HidNpadButton_A);
        return;
    }
    int n_acc = 0, n_dev = 0, n_other = 0, n_lay = 0;
    for (int i = 0; i < ne; i++) {
        if (es[i].type == 1) n_acc++; else if (es[i].type == 3) n_dev++; else n_other++;
        if (es[i].layout_ok) n_lay++;
    }
    say("arquivos em /save: %d | com cabecalho DISF valido: %d\n", total, ne);
    say("conta: %d | dispositivo: %d | outros (sistema/cache...): %d\n", n_acc, n_dev, n_other);
    say("estrutura interna reconhecida: %d de %d\n", n_lay, ne);
    if (ne > 0 && n_lay == 0) say("AVISO: nenhum cabecalho bateu com o layout documentado.\n");

    int old_cat = g_ncat;
    if (cat_save(CATALOG_PATH, es, ne) == 0) {
        catalog_reload();
        for (int i = 0; i < g_ntitles; i++) apply_catalog(&g_titles[i]);
        say("catalogo salvo: %s (%d saves; antes %d)\n", CATALOG_PATH, g_ncat, old_cat);
    } else {
        say("ERRO ao salvar o catalogo\n");
    }

    int ready = 0;
    for (int i = 0; i < g_ntitles; i++) if (!g_titles[i].installed && g_titles[i].from_catalog) ready++;
    say("\nJogos com backup, NAO instalados e cobertos pelo catalogo: %d\n", ready);
    if (ready) say("Use X (simular) e Y (restaurar) no menu: os saves serao criados\nantes da instalacao e ja estarao la quando o jogo for instalado.\n");

    g_paging = false;
    say("\nA: ver saves por perfil | Y: extrair containers brutos (.bin) | B: voltar\n");
    u64 d = wait_buttons(HidNpadButton_Y | HidNpadButton_B | HidNpadButton_A);
    if (d & HidNpadButton_A) screen_by_profile();
    else if (d & HidNpadButton_Y) extract_all(v, es, ne);
    free(es);
    ub_close(v);
}

static void fmt_when(long long when, char* out, size_t n)
{
    time_t t = (time_t)when;
    struct tm* tmv = localtime(&t);
    if (!tmv) { snprintf(out, n, "(data invalida)"); return; }
    strftime(out, n, "%Y-%m-%d %H:%M:%S", tmv);
}

static void screen_pending(void)
{
    consoleClear(); g_lines = 0; g_paging = true;
    log_header("pendentes");
    say("=== Saves criados antes da instalacao ===\n");
    PendRec* r = NULL;
    int n = pending_load(&r);
    if (n == 0) say("Nenhum.\n");
    int ok = 0, wait = 0, warn = 0;
    u64 total = 0;
    for (int i = 0; i < n; i++) {
        const Title* t = title_find(r[i].tid);
        char msg[300], when[32];
        int st = pending_status(&r[i], t, msg, sizeof msg);
        if (st == 0) ok++; else if (st == 1) wait++; else warn++;
        if (r[i].size > 0) total += (u64)r[i].size;
        char dn[NAME_LEN] = "";
        if (t) title_display_name(t, dn, sizeof dn);
        fmt_when(r[i].when, when, sizeof when);
        say("[%s] %016" PRIx64 " %s %s\n    %s\n    criado em %s\n", st == 0 ? "ok   " : (st == 1 ? "aguar" : "ATENC"), r[i].tid,
            r[i].type == 3 ? "disp " : "conta", dn, msg, when);
    }
    if (n) say("\nconferem: %d | aguardando instalacao: %d | atencao: %d\n", ok, wait, warn);
    if (n) say("total declarado: %" PRIu64 " KiB\n", total / 1024);
    say("\nB: voltar\n");
    g_paging = false;
    free(r);
    wait_buttons(HidNpadButton_B | HidNpadButton_A);
}

static void screen_help(void)
{
    consoleClear(); g_lines = 0; g_paging = true;
    log_header("ajuda");
    say("=== AJUDA ===\n\n");
    say("O app restaura backups de JKSV_PRONTO nos saves do Switch.\n");
    say("Padrao: nao escreve. A = diagnostico, X = simular, Y = restaurar.\n\n");
    say("Seguranca:\n");
    say("- Sobrescrever exige confirmacao ZL+ZR+A.\n");
    say("- Antes de sobrescrever, o save atual vai para undo/<TitleID>/....\n");
    say("- Depois de copiar, confere arquivos/tamanho; so commita se estiver ok.\n");
    say("- Se o save ja e identico, nada e escrito.\n");
    say("- 'pular' (padrao) nao toca em saves com arquivos.\n\n");
    say("Caminhos:\n");
    say("- backups: sdmc:/JKSV_PRONTO/<TitleID>/<pasta>\n");
    say("- trabalho: sdmc:/switch/restore_saves/ (catalogo, pending, log, undo)\n");
    say("- user.bin: sdmc:/user.bin (ou .00/.01...) e chaves em switch/prod.keys\n\n");
    say("Limites conhecidos:\n");
    say("- nao abre o interior DISF dos containers; use hactool no PC.\n");
    say("- user.bin testado com imagens sinteticas; console real pendente.\n");
    say("- pesquisa online envia apenas TitleID; pode falhar ou mudar.\n\n");
    say("B: voltar\n");
    g_paging = false;
    wait_buttons(HidNpadButton_B | HidNpadButton_A);
}

static void screen_main(void)
{
    while (appletMainLoop() && !g_quit) {
        consoleClear(); g_lines = 0;
        int tbk = 0, trok = 0;
        for (int i = 0; i < g_ntitles; i++) {
            tbk += g_titles[i].nbk;
            for (int j = 0; j < g_titles[i].nbk; j++) if (backup_restorable(&g_titles[i], j)) trok++;
        }
        printf("=== Restore Saves ===\n");
        printf("perfis: %d | titulos com backup: %d | backups: %d (restoraveis: %d)\n\n",
               g_nprof, g_ntitles, tbk, trok);
        printf("A: diagnostico (so le)\n");
        printf("X: simular TUDO (nao escreve)\n");
        printf("Y: RESTAURAR TUDO\n");
        printf("L: escolher um titulo\n");
        printf("ZL: user.bin (catalogo / extracao)\n");
        printf("B: saves por perfil (do catalogo)\n");
        printf("-: saves criados antes da instalacao\n");
        printf("Stick R: ajuda\n");
        if (g_ncat) printf("catalogo do user.bin: %d saves\n\n", g_ncat);
        else printf("catalogo do user.bin: vazio (ZL para ler user.bin)\n\n");
        printf("R : save com dados: %s\n", g_overwrite ? "SOBRESCREVER" : "pular");
        printf("ZR: owner_id ao criar: %s\n\n", OWNER_NAMES[g_owner_mode]);
        printf("+: sair\n");
        consoleUpdate(NULL);

        u64 d = wait_buttons(HidNpadButton_A | HidNpadButton_X | HidNpadButton_Y | HidNpadButton_L |
                             HidNpadButton_R | HidNpadButton_ZR | HidNpadButton_ZL | HidNpadButton_Minus |
                             HidNpadButton_B | HidNpadButton_Plus | HidNpadButton_StickR);
        if (g_quit) return;
        if (d & HidNpadButton_Plus) return;
        if (d & HidNpadButton_A) screen_diagnostic();
        else if (d & HidNpadButton_X) run_title_list(MODE_SIM, -1);
        else if (d & HidNpadButton_StickR) screen_help();
        else if (d & HidNpadButton_Y) {
            consoleClear(); g_lines = 0; g_paging = false;
            say("Antes: faca backup dos saves atuais com o Checkpoint.\n");
            char msg[600];
            snprintf(msg, sizeof msg,
                "Restaurar TODOS os titulos de verdade?\n"
                "%d titulo(s), %d backup(s), %d restoravel(is).\n%s",
                g_ntitles, tbk, trok,
                g_overwrite ? "Modo SOBRESCREVER: saves com dados serao sobrescritos (com copia de seguranca)."
                            : "Modo pular: saves com dados nao serao alterados.");
            if (confirm(msg)) run_title_list(MODE_REAL, -1);
        }
        else if (d & HidNpadButton_L) screen_pick_title();
        else if (d & HidNpadButton_ZL) screen_userbin();
        else if (d & HidNpadButton_B) screen_by_profile();
        else if (d & HidNpadButton_Minus) screen_pending();
        else if (d & HidNpadButton_R) g_overwrite = !g_overwrite;
        else if (d & HidNpadButton_ZR) g_owner_mode = (g_owner_mode + 1) % 3;
    }
}

// ---------------------------------------------------------------- main
int main(int argc, char** argv)
{
    (void)argc; (void)argv;
    consoleInit(NULL);
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    padInitializeDefault(&g_pad);

    mkdir("sdmc:/switch", 0777);
    mkdir(WORK_DIR, 0777);
    {   // rotaciona o log quando passa de 1 MiB
        struct stat lst;
        if (stat(LOG_PATH, &lst) == 0 && lst.st_size > 1024 * 1024) {
            remove(WORK_DIR "/log.old.txt");
            rename(LOG_PATH, WORK_DIR "/log.old.txt");
        }
    }
    g_log = fopen(LOG_PATH, "a");
    names_cache_load(NAMES_PATH);
    g_iobuf = malloc(IOBUF_SIZE);
    g_iobuf2 = malloc(IOBUF_SIZE);

    bool ready = true;
    Result rc;

    printf("Restore Saves - iniciando...\n");
    consoleUpdate(NULL);

    if (!g_iobuf || !g_iobuf2) { printf("sem memoria para o buffer de copia\n"); ready = false; }

    rc = accountInitialize(AccountServiceType_Application);
    if (ready && R_FAILED(rc)) { printf("accountInitialize falhou: 0x%X\n", (unsigned)rc); ready = false; }
    bool acc_ok = R_SUCCEEDED(rc);

    rc = nsInitialize();
    if (ready && R_FAILED(rc)) { printf("nsInitialize falhou: 0x%X\n", (unsigned)rc); ready = false; }
    bool ns_ok = R_SUCCEEDED(rc);

    if (ready && load_profiles() != 0) { printf("nao consegui listar os perfis\n"); ready = false; }

    if (ready) {
        load_manifest();
        int sr = scan_backups();
        if (sr == -1) { printf("pasta nao encontrada: %s\n", BACKUP_ROOT); ready = false; }
        else if (sr < 0) { printf("sem memoria ao ler os backups\n"); ready = false; }
    }
    if (ready) {
        catalog_reload();
        load_title_info();
        screen_main();
    } else {
        printf("\n+: sair\n");
        consoleUpdate(NULL);
        wait_buttons(HidNpadButton_Plus);
    }

    for (int i = 0; i < g_ntitles; i++) free(g_titles[i].bk);
    free(g_titles);
    free(g_man);
    free(g_cat);
    names_cache_clear();
    http_exit();
    free(g_iobuf);
    free(g_iobuf2);
    if (g_log) fclose(g_log);
    if (ns_ok) nsExit();
    if (acc_ok) accountExit();
    consoleExit(NULL);
    return 0;
}
