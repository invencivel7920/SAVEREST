// Teste de logica do restore_saves em PC. Inclui o main.c com main renomeado
// e substitui a API do Switch por simulacoes minimas.
#define main app_main
#include "../source/main.c"
#undef main
#include <assert.h>
#include <time.h>

static u64 last_create_id = 0, last_open_id = 0, last_create_owner = 0, first_create_owner = 0;
static s64 last_create_size = 0, last_create_journal = 0;
static u32 last_meta_size = 0;
static u8 last_meta_type = 0;
static int create_calls = 0, fail_first_owner = 0, exists = 0, committed = 0;

Result accountInitialize(AccountServiceType t) { (void)t; return 0; }
void accountExit(void) {}
Result accountListAllUsers(AccountUid* u, s32 m, s32* t) {
    (void)m; memset(u, 0, sizeof(AccountUid));
    u8 b[16] = {0x1a,0x2b,0x3c,0x4d,0,0,0,0,0xaa,0xbb,0xcc,0xdd,0x11,0x22,0x33,0x44};
    memcpy(&u[0], b, 16); *t = 1; return 0;
}
Result accountGetProfile(AccountProfile* o, AccountUid u) { (void)o; (void)u; return 0; }
Result accountProfileGet(AccountProfile* p, AccountUserData* d, AccountProfileBase* pb) {
    (void)p; (void)d; strcpy(pb->nickname, "Joao"); return 0;
}
void accountProfileClose(AccountProfile* p) { (void)p; }
Result nsInitialize(void) { return 0; }
void nsExit(void) {}
Result nsGetApplicationControlData(NsApplicationControlSource s, u64 id, NsApplicationControlData* b, size_t sz, u64* a) {
    (void)s; (void)sz;
    if (id == 0x0100000000030000ULL || id == 0x0100000000040000ULL) return 1;   // Zelda e Meteor: nao instalados
    memset(b, 0, sizeof *b);
    strcpy(b->nacp.lang[0].name, "Jogo");
    b->nacp.user_account_save_data_size = 0x3E00000;
    b->nacp.user_account_save_data_journal_size = 0x180000;
    b->nacp.device_save_data_size = id == 0x0100000000020000ULL ? 0x400000 : 0;
    b->nacp.device_save_data_journal_size = 0x80000;
    b->nacp.save_data_owner_id = id == 0x0100000000010000ULL ? 0x0100000000019000ULL : id;
    *a = sizeof *b; return 0;
}
Result fsCreateSaveDataFileSystem(const FsSaveDataAttribute* a, const FsSaveDataCreationInfo* c, const FsSaveDataMetaInfo* m) {
    (void)m; create_calls++; last_create_id = a->application_id;
    last_create_owner = c->owner_id; last_create_size = c->save_data_size; last_create_journal = c->journal_size;
    last_meta_size = m->size; last_meta_type = m->type;
    if (create_calls == 1) first_create_owner = c->owner_id;
    if (fail_first_owner && create_calls == 1) return 0x2002;
    assert(c->available_size == 0x4000);
    exists = 1; return 0;
}
Result fsOpen_SaveData(FsFileSystem* o, u64 id, AccountUid u) { (void)o; (void)u; last_open_id = id; return exists ? 0 : 0x202; }
Result fsOpen_DeviceSaveData(FsFileSystem* o, u64 id) { (void)o; last_open_id = id; return exists ? 0 : 0x202; }
Result fsDeleteSaveDataFileSystemBySaveDataAttribute(int s, const FsSaveDataAttribute* a) { (void)s; (void)a; return 0; }
void fsFsClose(FsFileSystem* f) { (void)f; }
int fsdevMountDevice(const char* n, FsFileSystem f) { (void)n; (void)f; return 0; }
int fsdevUnmountDevice(const char* n) { (void)n; return 0; }
Result fsdevCommitDevice(const char* n) { (void)n; committed++; return 0; }
void padConfigureInput(int n, int s) { (void)n; (void)s; }
void padInitializeDefault(PadState* p) { (void)p; }
void padUpdate(PadState* p) { (void)p; }
u64 padGetButtons(PadState* p) { (void)p; return 0; }
u64 padGetButtonsDown(PadState* p) { (void)p; return 0; }
void* consoleInit(void* p) { return p; }
void consoleUpdate(void* p) { (void)p; }
void consoleClear(void) {}
void consoleExit(void* p) { (void)p; }
bool appletMainLoop(void) { return true; }


// ---- rede simulada (http.c nao entra nos testes)
static bool net_available = true;
static int http_calls = 0, nurls = 0;
static char last_urls[16][300];
bool http_available(void) { return net_available; }
void http_init(void) {}
void http_exit(void) {}
void svcSleepThread(s64 ns) { (void)ns; }
int http_get(const char* url, char* body, size_t cap, long* status, char* err, size_t nerr) {
    http_calls++;
    if (nurls < 16) snprintf(last_urls[nurls++], 300, "%s", url);
    const char* p = strstr(url, "/nx/");
    unsigned long long tid = p ? strtoull(p + 4, NULL, 16) : 0;
    switch (tid) {
        case 0x0100000000030000ULL: *status = 200; snprintf(body, cap, "{\"id\":\"0100000000030000\",\"name\":\"The Legend of Zelda\\u2122: Breath of the Wild\"}"); return 0;
        case 0x0100000000077777ULL: *status = 200; snprintf(body, cap, "{\"id\":\"0100000000077777\",\"name\":\"Pok\\u00e9mon\\u2122 Shield\"}"); return 0;
        case 0x0100000000040000ULL: *status = 404; snprintf(body, cap, "{}"); return 0;
        default: snprintf(err, nerr, "sem conexao"); return -1;
    }
}

static const Backup* tb(const Title* t) {
    for (int i = 0; i < t->nbk; i++) if (!strcmp(t->bk[i].suffix, "1a2b3c4d")) return &t->bk[i];
    return NULL;
}
static int sh(const char* fmt, const char* a, const char* b) {
    char cmd[1200]; snprintf(cmd, sizeof cmd, fmt, a, b); return system(cmd);
}

int main(void) {
    g_iobuf = malloc(IOBUF_SIZE); g_iobuf2 = malloc(IOBUF_SIZE); g_paging = false;
    g_log = fopen(WORK_DIR "/log.txt", "a");

    // perfis, manifest, varredura
    assert(load_profiles() == 0 && g_nprof == 1 && strcmp(g_prof[0].nick, "Joao") == 0);
    load_manifest(); assert(g_nman == 2);
    assert(strcmp(man_lookup("Undertale_user_1a2b3c4d"), "1a2b3c4d00000000aabbccdd11223344") == 0);
    assert(scan_backups() == 0 && g_ntitles == 4);
    load_title_info();
    Title* ut = &g_titles[0];
    assert(ut->tid == 0x0100000000010000ULL && ut->nbk == 2 && ut->installed);
    assert(ut->app_id == 0x0100000000010000ULL && ut->owner_id == 0x0100000000019000ULL);

    // casamento
    int how = -1, m;
    for (int i = 0; i < ut->nbk; i++) {
        const Backup* b = &ut->bk[i];
        m = match_profile(b, &how);
        if (!strcmp(b->suffix, "1a2b3c4d")) assert(m == 0 && how == 0 && b->has_full);
        else assert(m == -1);
    }
    Title* z = &g_titles[2];
    assert(match_profile(&z->bk[0], &how) == -1);
    assert(g_titles[1].bk[0].device);
    Backup nb; memset(&nb, 0, sizeof nb);
    strcpy(nb.suffix, "1a2b3c4d"); assert(match_profile(&nb, &how) == 0 && how == 10);
    strcpy(nb.suffix, "4d3c2b1a"); assert(match_profile(&nb, &how) == 0 && how == 11);

    // 1) save nao existe: cria (1a tentativa falha -> retry) e copia
    fail_first_owner = 1;
    Summary s1 = {0}; g_prog_n = 9;
    restore_one(ut, tb(ut), MODE_REAL, &s1);
    // application_id = TitleID; owner_id (NACP) vai em CreationInfo.owner_id separado.
    // application_id = TitleID nos dois; owner_id (NACP) e tentado primeiro (modo 0),
    // e o retry usa TitleID como owner (modo 1). first_create_owner = NACP.
    assert(last_create_id == 0x0100000000010000ULL && last_open_id == 0x0100000000010000ULL);
    assert(first_create_owner == 0x0100000000019000ULL);
    assert(last_create_owner == 0x0100000000010000ULL);   // retry com owner=TitleID
    assert(s1.created == 1 && s1.restored == 1 && s1.errors == 0 && create_calls == 2 && committed == 1);
    assert(sh("cmp '%s/bk/0100000000010000/Undertale_user_1a2b3c4d/sub/big.bin' '%s/save/sub/big.bin'", FIXTURE, FIXTURE) == 0);
    assert(sh("cmp '%s/bk/0100000000010000/Undertale_user_1a2b3c4d/file0.dat' '%s/save/file0.dat'", FIXTURE, FIXTURE) == 0);

    // 2) rodar de novo: o save ja contem o backup -> identico, sem escrever
    int c0 = committed;
    Summary s2 = {0}; restore_one(ut, tb(ut), MODE_REAL, &s2);
    assert(s2.same == 1 && s2.restored == 0 && committed == c0);

    // 3) save alterado + modo pular -> pula e nao mexe
    assert(sh("echo changed > '%s/save/file0.dat'; true%s", FIXTURE, "") == 0);
    Summary s3 = {0}; restore_one(ut, tb(ut), MODE_REAL, &s3);
    assert(s3.skipped == 1 && s3.restored == 0);
    assert(sh("grep -q changed '%s/save/file0.dat'%s", FIXTURE, "") == 0);

    // 4) save alterado + sobrescrever -> copia de seguranca + restaura
    g_overwrite = true;
    Summary s4 = {0}; restore_one(ut, tb(ut), MODE_REAL, &s4);
    assert(s4.restored == 1 && s4.errors == 0);
    assert(sh("cmp '%s/bk/0100000000010000/Undertale_user_1a2b3c4d/file0.dat' '%s/save/file0.dat'", FIXTURE, FIXTURE) == 0);
    assert(sh("grep -rq changed '%s/work/undo'%s", FIXTURE, "") == 0);   // o valor antigo foi guardado

    // 5) simulacao nao escreve
    exists = 0; int cc = create_calls;
    Summary s5 = {0}; restore_one(ut, tb(ut), MODE_SIM, &s5);
    assert(s5.created == 1 && create_calls == cc);

    // 6) nao instalado e dispositivo
    Summary s6 = {0}; restore_title(z, MODE_SIM, &s6); assert(s6.missing == 1);
    Summary s7 = {0}; restore_title(&g_titles[1], MODE_SIM, &s7); assert(s7.created == 1);

    // 7) verificacao: arquivo truncado no destino e detectado; conteudo diferente so pela comparacao profunda
    char src[600]; snprintf(src, sizeof src, "%s/bk/0100000000010000/Undertale_user_1a2b3c4d", FIXTURE);
    assert(tree_contains(src, SAVE_ROOT, true, 0));
    assert(sh("printf 'HELLO\\n' > '%s/save/file0.dat'%s", FIXTURE, "") == 0);   // mesmo tamanho, conteudo diferente
    assert(tree_contains(src, SAVE_ROOT, false, 0) && !tree_contains(src, SAVE_ROOT, true, 0));
    assert(sh(": > '%s/save/file0.dat'%s", FIXTURE, "") == 0);                    // truncado
    assert(!tree_contains(src, SAVE_ROOT, false, 0));

    // 8) jogo NAO instalado, coberto pelo catalogo do user.bin: cria o save antes da instalacao
    static CatEntry cat[2];
    memset(cat, 0, sizeof cat);
    u8 prof[16] = {0x1a,0x2b,0x3c,0x4d,0,0,0,0,0xaa,0xbb,0xcc,0xdd,0x11,0x22,0x33,0x44};
    cat[0].tid = 0x0100000000030000ULL; cat[0].type = 1; memcpy(cat[0].uid, prof, 16);
    cat[0].owner_id = 0x0100000000030007ULL; cat[0].data_size = 0x1000000; cat[0].journal_size = 0x100000;
    cat[1].tid = 0x0100000000040000ULL; cat[1].type = 1; memcpy(cat[1].uid, prof, 16);
    cat[1].owner_id = 0x0100000000040001ULL; cat[1].data_size = 0x800000; cat[1].journal_size = 0x80000;
    g_cat = cat; g_ncat = 2;
    for (int i = 0; i < g_ntitles; i++) apply_catalog(&g_titles[i]);
    Title* mt = &g_titles[3];
    assert(!mt->installed && mt->from_catalog && mt->user_size == 0x800000 && mt->owner_id == 0x0100000000040001ULL);
    assert(mt->app_id == 0x0100000000040000ULL);
    assert(!g_titles[0].from_catalog && g_titles[0].app_id == 0x0100000000010000ULL);   // instalado sem catalogo: application_id = TitleID

    Title nocat = *mt; nocat.from_catalog = false;                          // sem catalogo continua pulando
    Summary s8 = {0}; restore_title(&nocat, MODE_SIM, &s8); assert(s8.missing == 1);

    exists = 0; int cc8 = create_calls;
    Summary s9 = {0}; restore_title(mt, MODE_SIM, &s9);
    assert(s9.created == 1 && create_calls == cc8);                          // simulacao nao cria

    g_overwrite = false;
    Summary s10 = {0}; restore_title(mt, MODE_REAL, &s10);
    assert(s10.created == 1 && s10.preseed == 1 && s10.errors == 0);
    assert(last_create_id == 0x0100000000040000ULL && last_create_owner == 0x0100000000040001ULL);
    assert(last_create_size == 0x800000 && last_create_journal == 0x80000);
    assert(sh("grep -q 'data' '%s/save/data.dat'%s", FIXTURE, "") == 0);

    Summary s11 = {0}; restore_title(&g_titles[2], MODE_REAL, &s11);         // Zelda: UID nao casa com nenhum perfil
    assert(s11.created == 0 && s11.skipped == 1);

    // 9) pendentes: aguardando -> instalado (confere / owner diferente / tamanho maior)
    PendRec* pr = NULL; int np = pending_load(&pr);
    assert(np == 1 && pr[0].tid == 0x0100000000040000ULL && pr[0].owner_id == 0x0100000000040001ULL && pr[0].type == 1);
    char msg[300];
    assert(pending_status(&pr[0], mt, msg, sizeof msg) == 1);
    mt->installed = true; mt->nacp_owner = 0x0100000000040001ULL; mt->user_size = 0x800000;
    assert(pending_status(&pr[0], mt, msg, sizeof msg) == 0);
    mt->nacp_owner = 0x0100000000040002ULL;
    assert(pending_status(&pr[0], mt, msg, sizeof msg) == 2 && strstr(msg, "NACP pede"));
    mt->nacp_owner = 0x0100000000040001ULL; mt->user_size = 0x900000;
    assert(pending_status(&pr[0], mt, msg, sizeof msg) == 2 && strstr(msg, "maior"));
    free(pr);

    // 10) saves por perfil: perfil conhecido, perfil inexistente no console, dispositivo
    mt->installed = false;
    static CatEntry cv[5];
    memset(cv, 0, sizeof cv);
    u8 other[16] = {0xde,0xad,0xbe,0xef,0xde,0xad,0xbe,0xef,0xde,0xad,0xbe,0xef,0xde,0xad,0xbe,0xef};
    cv[0].tid = 0x0100000000040000ULL; cv[0].type = 1; memcpy(cv[0].uid, prof, 16); cv[0].data_size = 0x800000;   // Meteor, nao instalado
    cv[1].tid = 0x0100000000010000ULL; cv[1].type = 1; memcpy(cv[1].uid, prof, 16); cv[1].data_size = 0x3E00000;  // Undertale, instalado
    cv[2].tid = 0x0100000000030000ULL; cv[2].type = 1; memcpy(cv[2].uid, other, 16); cv[2].data_size = 0x1000000; // Zelda, perfil desconhecido
    cv[3].tid = 0x0100000000020000ULL; cv[3].type = 3; cv[3].data_size = 0x400000;                                // Smash, dispositivo
    cv[4].tid = 0x0100000000099999ULL; cv[4].type = 1; memcpy(cv[4].uid, prof, 16); cv[4].data_size = 0x100000;   // instalado, sem backup
    g_cat = cv; g_ncat = 5;
    ProfView pv;
    assert(pv_build(&pv) && pv.n == 3);
    assert(pv.g[0].known && pv.g[0].prof == 0 && pv.g[0].n == 3);                          // Joao: ordenado por TitleID
    assert(pv.g[0].rows[0].tid == 0x0100000000010000ULL && pv.g[0].rows[0].installed && pv.g[0].rows[0].has_backup);
    assert(strcmp(pv.g[0].rows[0].name, "Jogo") == 0);
    assert(pv.g[0].rows[1].tid == 0x0100000000040000ULL && !pv.g[0].rows[1].installed && pv.g[0].rows[1].has_backup);
    assert(strcmp(pv.g[0].rows[1].name, "Meteor") == 0);                                    // nome vem da pasta do backup
    assert(pv.g[0].rows[2].tid == 0x0100000000099999ULL && pv.g[0].rows[2].installed && !pv.g[0].rows[2].has_backup);
    assert(pv.g[0].with_backup == 2 && pv.g[0].installed == 2);
    assert(!pv.g[1].known && !pv.g[1].device && pv.g[1].n == 1);                            // perfil que nao existe no console
    assert(strcmp(pv.g[1].rows[0].name, "Zelda") == 0 && !pv.g[1].rows[0].installed && pv.g[1].rows[0].has_backup);
    assert(pv.g[2].device && pv.g[2].n == 1 && pv.g[2].rows[0].tid == 0x0100000000020000ULL && pv.g[2].rows[0].has_backup);
    char hdr[160];
    pv_header(&pv.g[0], hdr, sizeof hdr); assert(strstr(hdr, "Joao") && strstr(hdr, "1a2b3c4d"));
    pv_header(&pv.g[1], hdr, sizeof hdr); assert(strstr(hdr, "nao existe") && strstr(hdr, "deadbeef"));
    pv_report(&pv, FIXTURE "/work/saves_por_perfil.txt");
    assert(sh("grep -q 'Joao' '%s/work/saves_por_perfil.txt' && grep -q 'Meteor.*nao instalado.*com backup' '%s/work/saves_por_perfil.txt'", FIXTURE, FIXTURE) == 0);
    pv_free(&pv);
    g_ncat = 0;
    assert(!pv_build(&pv));                                                                 // catalogo vazio

    // 11) identificacao de jogos: titledb.json local primeiro, depois consulta online (simulada)
    names_cache_clear();
    g_cat = cv; g_ncat = 5;
    { FILE* tf = fopen(FIXTURE "/work/titledb.json", "w"); assert(tf);
      fputs("{\"1\":{\"id\":\"0100000000066666\",\"name\":\"Jogo Local\"}}", tf); fclose(tf); }
    u64 q[] = {0x0100000000030000ULL, 0x0100000000040000ULL, 0x0100000000077777ULL, 0x0100000000088888ULL, 0x0100000000066666ULL};
    NameStats nst; const long T0 = 1000000;
    online_identify(q, 5, T0, &nst);
    assert(nst.total == 5 && nst.local == 1 && nst.ok == 2 && nst.nf == 1 && nst.err == 1 && !nst.aborted);
    assert(http_calls == 4);                                                  // o achado no arquivo local nao vai para a rede
    assert(strcmp(last_urls[0], "https://api.nlib.cc/nx/0100000000030000?fields=name") == 0);
    char nmb[NAME_LEN];
    assert(names_cache_get(0x0100000000030000ULL, T0, NF_RETRY_SECS, nmb, sizeof nmb) == NAME_OK);
    assert(strcmp(nmb, "The Legend of Zelda: Breath of the Wild") == 0);
    assert(names_cache_get(0x0100000000077777ULL, T0, NF_RETRY_SECS, nmb, sizeof nmb) == NAME_OK && strcmp(nmb, "Pokemon Shield") == 0);
    assert(names_cache_get(0x0100000000066666ULL, T0, NF_RETRY_SECS, nmb, sizeof nmb) == NAME_OK && strcmp(nmb, "Jogo Local") == 0);
    assert(names_cache_get(0x0100000000040000ULL, T0, NF_RETRY_SECS, nmb, sizeof nmb) == NAME_NOTFOUND);
    assert(names_cache_get(0x0100000000088888ULL, T0, NF_RETRY_SECS, nmb, sizeof nmb) == NAME_UNKNOWN);   // erro de rede nao e guardado
    names_cache_clear();
    assert(names_cache_load(FIXTURE "/work/names.tsv") == 0);                  // gravado em disco
    assert(names_cache_get(0x0100000000030000ULL, T0, NF_RETRY_SECS, nmb, sizeof nmb) == NAME_OK);

    // URL base configuravel
    char base[300];
    names_base_url(base, sizeof base); assert(strcmp(base, "https://api.nlib.cc") == 0);
    { FILE* cf = fopen(FIXTURE "/work/names.conf", "w"); fputs("# comentario\nurl=http://exemplo.local:3000/\n", cf); fclose(cf); }
    names_base_url(base, sizeof base); assert(strcmp(base, "http://exemplo.local:3000") == 0);
    { FILE* cf = fopen(FIXTURE "/work/names.conf", "w"); fputs("url=ftp://invalido\n", cf); fclose(cf); }
    names_base_url(base, sizeof base); assert(strcmp(base, "https://api.nlib.cc") == 0);
    remove(FIXTURE "/work/names.conf");

    // o que ja foi pesquisado nao e pesquisado de novo; "nao achado" volta depois do prazo
    ProfView pv2;
    assert(pv_build(&pv2));
    u64* un = NULL;
    assert(collect_unresolved(&pv2, T0, &un) == 0); free(un);
    assert(collect_unresolved(&pv2, T0 + NF_RETRY_SECS + 1, &un) == 1 && un[0] == 0x0100000000040000ULL); free(un);
    // prioridade dos nomes: NACP > pesquisa > pasta do backup
    names_cache_put(0x0100000000010000ULL, NAME_OK, "NOME ONLINE", T0);        // jogo instalado: a NACP vence
    pv_free(&pv2);
    assert(pv_build(&pv2));
    assert(strcmp(pv2.g[0].rows[0].name, "Jogo") == 0);
    assert(strcmp(pv2.g[1].rows[0].name, "The Legend of Zelda: Breath of the Wild") == 0);   // nao instalado: pesquisa
    pv_free(&pv2);
    char dn[NAME_LEN];
    title_display_name(&g_titles[2], dn, sizeof dn); assert(strcmp(dn, "The Legend of Zelda: Breath of the Wild") == 0);
    title_display_name(&g_titles[3], dn, sizeof dn); assert(strcmp(dn, "Meteor") == 0);       // "nao achado" expirou: cai na pasta do backup

    // 12) jogo INSTALADO com entrada no catalogo: mantem owner_id/tamanhos da NACP (nao do catalogo)
    static CatEntry cv_inst[1];
    memset(cv_inst, 0, sizeof cv_inst);
    cv_inst[0].tid = 0x0100000000010000ULL; cv_inst[0].type = 1; memcpy(cv_inst[0].uid, prof, 16);
    cv_inst[0].owner_id = 0x010000000001DEADULL;   // propositalmente diferente da NACP (0x19000)
    cv_inst[0].data_size = 0x11111111;
    g_cat = cv_inst; g_ncat = 1;
    apply_catalog(&g_titles[0]);   // Undertale instalado
    assert(g_titles[0].installed);
    assert(g_titles[0].owner_id == 0x0100000000019000ULL);   // NACP preservado, nao sobrescrito
    assert(g_titles[0].user_size == 0x3E00000);              // NACP
    assert(g_titles[0].app_id == 0x0100000000010000ULL);     // TitleID
    g_cat = cv; g_ncat = 5;                                  // restaura estado da secao 11

    // 13) save de DISPOSITIVO: application_id = TitleID e meta 0x40060/Thumbnail
    exists = 0;
    Summary s13 = {0};
    restore_title(&g_titles[1], MODE_REAL, &s13);   // Smash (dispositivo), instalado
    assert(s13.created == 1 && s13.errors == 0);
    assert(last_create_id == 0x0100000000020000ULL);        // application_id = TitleID
    assert(last_create_owner == 0x0100000000020000ULL);      // owner (NACP == tid para Smash no stub)
    assert(last_meta_size == 0x40060 && last_meta_type == 1); // meta tambem para dispositivo
    assert(last_create_size == 0x400000 && last_create_journal == 0x80000);

    // 14) selecao de saves: informar o estado de cada backup e restaurar so o escolhido
    {
        static Backup bks[4];
        static Title tt;
        memset(bks, 0, sizeof bks);
        memset(&tt, 0, sizeof tt);
        tt.tid = 0x0100000000010000ULL;
        snprintf(tt.tidhex, sizeof tt.tidhex, "%016" PRIx64, tt.tid);
        tt.installed = true;
        tt.user_size = 0x100000;
        tt.dev_size = 0x200000;
        tt.nbk = 4;
        tt.bk = bks;
        strcpy(bks[0].dir, "Undertale_user_1a2b3c4d"); strcpy(bks[0].suffix, "1a2b3c4d");
        strcpy(bks[1].dir, "Nao_existente_user_99999999"); strcpy(bks[1].suffix, "99999999");
        strcpy(bks[2].dir, "Undertale_user_1a2b3c4d"); strcpy(bks[2].suffix, "1a2b3c4d");
        strcpy(bks[3].dir, "Smash_user_00000000"); bks[3].device = true; strcpy(bks[3].suffix, "00000000");

        BackupInfo bi;
        backup_info(&tt, 0, &bi);
        assert(bi.profile_ok && !bi.ambiguous && bi.size_ok && bi.size == 0x100000 && strcmp(bi.who, "Joao") == 0);
        backup_info(&tt, 1, &bi);
        assert(!bi.profile_ok && bi.size_ok && strcmp(bi.who, "sem perfil no console") == 0);
        backup_info(&tt, 3, &bi);
        assert(bi.device && bi.profile_ok && bi.size == 0x200000 && strcmp(bi.who, "dispositivo") == 0);

        int nprof_old = g_nprof;
        g_prof[1] = g_prof[0];       // mesmo UID -> ambiguo
        g_nprof = 2;
        backup_info(&tt, 2, &bi);
        assert(bi.ambiguous && !bi.profile_ok && strcmp(bi.who, "casa com 2+ perfis") == 0);
        g_nprof = nprof_old;

        assert(backup_restorable(&tt, 0) && !backup_restorable(&tt, 1) && backup_restorable(&tt, 3));

        g_overwrite = false;
        exists = 0;
        int one[1] = {0};
        Summary s14 = {0};
        g_prog_n = 1;
        restore_indices(&tt, one, 1, MODE_REAL, &s14);
        assert(s14.created == 1 && s14.restored == 1 && s14.skipped == 0 && s14.errors == 0);
        assert(s14.bytes > 0);

        int bad[1] = {1};
        Summary s15 = {0};
        restore_indices(&tt, bad, 1, MODE_REAL, &s15);
        assert(s15.skipped == 1 && s15.created == 0 && s15.errors == 0 && s15.bytes == 0);
    }

    // 15) missing conta por save (nao por titulo) quando nao instalavel
    {
        static Backup bks2[2];
        static Title tt2;
        memset(bks2, 0, sizeof bks2); memset(&tt2, 0, sizeof tt2);
        tt2.tid = 0x01000000AAAA0000ULL; snprintf(tt2.tidhex, sizeof tt2.tidhex, "%016" PRIx64, tt2.tid);
        tt2.installed = false; tt2.from_catalog = false; tt2.user_size = 0;
        tt2.nbk = 2; tt2.bk = bks2;
        strcpy(bks2[0].dir, "A_user_1a2b3c4d"); strcpy(bks2[0].suffix, "1a2b3c4d");
        strcpy(bks2[1].dir, "B_user_1a2b3c4d"); strcpy(bks2[1].suffix, "1a2b3c4d");
        Summary sm = {0};
        restore_title(&tt2, MODE_SIM, &sm);
        assert(sm.missing == 2 && sm.created == 0 && sm.restored == 0 && sm.errors == 0);
    }

    // 16) undo: nao colide quando chamado no mesmo segundo (sufixo _2, _3...)
    {
        mkdirs(WORK_DIR "/undo/0100000000010000");
        char p1[512], p2[512];
        // monta um save minimo em SAVE_ROOT
        mkdirs(SAVE_ROOT);
        assert(sh("rm -rf '%s'/* && echo hi > '%s/x.txt'", SAVE_ROOT, SAVE_ROOT) == 0);
        bool ok1 = make_undo(&g_titles[0], tb(&g_titles[0]), p1, sizeof p1);
        bool ok2 = make_undo(&g_titles[0], tb(&g_titles[0]), p2, sizeof p2);
        assert(ok1 && ok2);
        assert(strcmp(p1, p2) != 0);
        assert(sh("test -f '%s/x.txt'%s", p1, "") == 0);
        assert(sh("test -f '%s/x.txt'%s", p2, "") == 0);
        // restaura conteudo de SAVE_ROOT esperado pelos testes anteriores
        sh("rm -rf '%s'/*", SAVE_ROOT, "");
    }

    // 17) desempenho/escala (PC): copia e comparacao de arvore com muitos arquivos
    {
        char srcd[512], dstd[512];
        snprintf(srcd, sizeof srcd, "%s/perf_src", FIXTURE);
        snprintf(dstd, sizeof dstd, "%s/perf_dst", FIXTURE);
        mkdirs(srcd);
        sh("rm -rf '%s' '%s'", srcd, dstd);
        mkdirs(srcd);
        mkdirs(dstd);
        for (int i = 0; i < 120; i++) {
            char fp[700]; snprintf(fp, sizeof fp, "%s/f_%03d.bin", srcd, i);
            FILE* f = fopen(fp, "wb"); assert(f);
            unsigned char buf[4096]; memset(buf, (unsigned char)i, sizeof buf);
            fwrite(buf, 1, sizeof buf, f); fclose(f);
        }
        // adiciona um arquivo maior (~2MB) para exercitar o loop de copia
        char big[700]; snprintf(big, sizeof big, "%s/big.bin", srcd);
        { FILE* f=fopen(big,"wb"); assert(f); unsigned char b[4096]; memset(b,7,sizeof b); for(int k=0;k<512;k++) fwrite(b,1,sizeof b,f); fclose(f); }

        clock_t t0 = clock();
        bool okc = copy_tree(srcd, dstd, 0);
        if (!okc) { printf("perf copy fail: %s\n", g_fail); }
        assert(okc);
        clock_t t1 = clock();
        assert(tree_contains(srcd, dstd, true, 0));
        clock_t t2 = clock();
        // copia deve ser identica
        assert(tree_contains(srcd, dstd, false, 0));
        double copy_ms = (double)(t1 - t0) * 1000.0 / CLOCKS_PER_SEC;
        double cmp_ms = (double)(t2 - t1) * 1000.0 / CLOCKS_PER_SEC;
        printf("perf: copy=%0.1fms deep-compare=%0.1fms (121 arquivos, ~2.5MB)\n", copy_ms, cmp_ms);
        assert(copy_ms < 5000.0 && cmp_ms < 5000.0); // limite folgado (PC lento/CI)
        sh("rm -rf '%s' '%s'", srcd, dstd);
    }

    // 3 erros seguidos interrompem; sem suporte a rede so vale o arquivo local
    u64 bad[] = {0x0100000000E00001ULL, 0x0100000000E00002ULL, 0x0100000000E00003ULL, 0x0100000000E00004ULL, 0x0100000000E00005ULL};
    int before = http_calls;
    online_identify(bad, 5, T0, &nst);
    assert(nst.aborted && nst.err == 3 && http_calls == before + 3);
    net_available = false; before = http_calls;
    online_identify(bad, 5, T0, &nst);
    assert(nst.no_net && http_calls == before);
    net_available = true;

    puts("TODOS OS TESTES PASSARAM");
    return 0;
}
