// Testes do leitor de user.bin: AES-XTS, FAT32 (nomes longos, cadeias nao contiguas, partes
// divididas), catalogo de saves, extracao bruta e CSV. Fixtures em FIXTURE (make_fixture.py).
#include "../source/userbin.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FX FIXTURE
static const u8 PROFILE[16] = {0x1a,0x2b,0x3c,0x4d,0,0,0,0,0xaa,0xbb,0xcc,0xdd,0x11,0x22,0x33,0x44};

static const CatEntry* by_id(const CatEntry* c, int n, u64 id) {
    for (int i = 0; i < n; i++) if (c[i].save_id == id) return &c[i];
    return NULL;
}

static void check_catalog(Vol* v, int expect_total) {
    CatEntry* c = NULL; int n = 0, total = 0; char err[200] = "";
    assert(ub_scan(v, &c, &n, &total, err, sizeof err) == 0);
    printf("  scan: %d arquivos em /save, %d com DISF valido\n", total, n);
    assert(total == expect_total && n == 6);
    assert(by_id(c, n, 0xD) == NULL);                              // lixo sem DISF
    const CatEntry* a = by_id(c, n, 0x8);
    assert(a && a->tid == 0x0100000000010000ULL && a->type == 1 && a->index == 0);
    assert(memcmp(a->uid, PROFILE, 16) == 0);
    assert(a->owner_id == 0x0100000000019000ULL);
    assert(a->data_size == 0x3E00000 && a->journal_size == 0x180000 && a->commit_id == 10);  // extra A (mais novo)
    assert(a->layout_ok);
    const CatEntry* d = by_id(c, n, 0xA);
    assert(d && d->type == 3 && d->tid == 0x0100000000020000ULL && d->data_size == 0x400000);
    for (int i = 0; i < 16; i++) assert(d->uid[i] == 0);
    const CatEntry* z = by_id(c, n, 0xB);
    assert(z && z->tid == 0x0100000000030000ULL && z->type == 1);
    const CatEntry* sys = by_id(c, n, 0xC);
    assert(sys && sys->type == 0 && sys->tid == 0);
    const CatEntry* part = by_id(c, n, 0xE);
    assert(part && !part->layout_ok);                              // DISF sem os outros magics
    const CatEntry* m = by_id(c, n, 0x10);
    assert(m && m->owner_id == 0x0100000000040001ULL && m->tid == 0x0100000000040000ULL);

    // extracao bruta + verificacao
    char dst[300], cmd[700];
    int ok = 0;
    for (int i = 0; i < n; i++) {
        snprintf(dst, sizeof dst, FX "/out_%016llx.bin", (unsigned long long)c[i].save_id);
        unsigned crc = 0;
        assert(ub_extract(v, &c[i], dst, &crc, err, sizeof err) == 0);
        snprintf(cmd, sizeof cmd, "cmp '%s' '" FX "/raw/%016llx.bin'", dst, (unsigned long long)c[i].save_id);
        assert(system(cmd) == 0);
        ok++;
    }
    assert(ok == 6);

    // csv: ida e volta
    char csv[300]; snprintf(csv, sizeof csv, FX "/catalog.csv");
    assert(cat_save(csv, c, n) == 0);
    CatEntry* l = NULL; int ln = 0;
    assert(cat_load(csv, &l, &ln) == 0 && ln == n);
    for (int i = 0; i < n; i++) {
        assert(l[i].tid == c[i].tid && l[i].save_id == c[i].save_id && l[i].owner_id == c[i].owner_id);
        assert(l[i].data_size == c[i].data_size && l[i].journal_size == c[i].journal_size);
        assert(l[i].type == c[i].type && l[i].commit_id == c[i].commit_id && l[i].layout_ok == c[i].layout_ok);
        assert(memcmp(l[i].uid, c[i].uid, 16) == 0);
    }
    free(l); free(c);
}

int main(void) {
    char info[200], err[200];
    Vol* v = NULL;

    // chaves
    u8 bis[4][32]; bool have[4];
    assert(ub_parse_keys(FX "/prod.keys", bis, have) == 0);
    assert(have[0] && have[1] && have[2] && have[3]);
    assert(ub_parse_keys(FX "/nao_existe.keys", bis, have) != 0);

    // 1) texto plano ("direto")
    printf("plano\n");
    assert(ub_open(&v, FX "/user_plain.bin", NULL, info, sizeof info, err, sizeof err) == 0);
    printf("  %s\n", info); assert(strstr(info, "direto"));
    check_catalog(v, 7); ub_close(v);

    // 2) criptografado, com a chave certa (depois de um prod.keys de outro console)
    printf("criptografado\n");
    const char* both[] = { FX "/prod_wrong.keys", FX "/prod.keys", NULL };
    assert(ub_open(&v, FX "/user_enc.bin", both, info, sizeof info, err, sizeof err) == 0);
    printf("  %s\n", info); assert(strstr(info, "BIS key 3"));
    check_catalog(v, 7); ub_close(v);

    // 3) criptografado e dividido em partes (leituras que cruzam o limite entre partes)
    printf("dividido em partes\n");
    const char* good[] = { FX "/prod.keys", NULL };
    assert(ub_open(&v, FX "/user_split.bin.00", good, info, sizeof info, err, sizeof err) == 0);
    printf("  %s\n", info); assert(strstr(info, "3 parte"));
    check_catalog(v, 7); ub_close(v);

    // 4) falhas esperadas
    printf("falhas\n");
    const char* wrong[] = { FX "/prod_wrong.keys", NULL };
    assert(ub_open(&v, FX "/user_enc.bin", wrong, info, sizeof info, err, sizeof err) != 0 && v == NULL);
    printf("  chave errada: %s\n", err); assert(strstr(err, "nenhuma chave"));
    assert(ub_open(&v, FX "/user_enc.bin", NULL, info, sizeof info, err, sizeof err) != 0);
    printf("  sem chaves:   %s\n", err); assert(strstr(err, "nenhum prod.keys"));
    assert(ub_open(&v, FX "/nao_existe.bin", good, info, sizeof info, err, sizeof err) != 0);
    printf("  sem arquivo:  %s\n", err);

    puts("TESTES DO USER.BIN PASSARAM");
    return 0;
}
