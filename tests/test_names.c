// Testes do modulo de nomes: normalizacao, JSON de API, cache e varredura em fluxo do titledb.
#include "../source/names.c"
#include <assert.h>
#include <stdio.h>

static void eq(const char* got, const char* want) {
    if (strcmp(got, want) != 0) { fprintf(stderr, "esperado [%s] obtido [%s]\n", want, got); assert(0); }
}
static void fold(const char* in, const char* want) { char o[128]; names_fold(in, o, sizeof o); eq(o, want); }
static void js(const char* json, const char* key, const char* want) {
    char o[128] = "x";
    bool ok = names_json_string(json, strlen(json), key, o, sizeof o);
    if (want) { assert(ok); eq(o, want); } else assert(!ok);
}
static void write_file(const char* path, const char* text) { FILE* f = fopen(path, "w"); assert(f); fputs(text, f); fclose(f); }

int main(void) {
    // normalizacao
    fold("Pok\xc3\xa9mon\xe2\x84\xa2 Sword", "Pokemon Sword");
    fold("The Legend of Zelda\xe2\x84\xa2: Breath of the Wild", "The Legend of Zelda: Breath of the Wild");
    fold("Cr\xc3\xa8me Br\xc3\xbbl\xc3\xa9" "e", "Creme Brulee");
    fold("\xc3\x86sir Stra\xc3\x9f" "e", "AEsir Strasse");
    fold("Mario\xe2\x80\x99s \xe2\x80\x9c" "Big\xe2\x80\x9d Day \xe2\x80\x93 Deluxe", "Mario's \"Big\" Day - Deluxe");
    fold("  muitos   espacos \t aqui \n ", "muitos espacos aqui");
    fold("A\xc3\x98" "a\xc3\x99" "n\xc3\x98@\xc3\x99@", "AOaUnO@U@");
    fold("\xc3\x9e", "TH");
    fold("\xc3\xbe", "TH");
    fold("a\xc3\x97" "b", "axb");
    fold("a\xc3\xb7" "b", "a/b");
    fold("\xe3\x83\x89\xe3\x83\xa9\xe3\x82\xb4\xe3\x83\xb3", "(outro alfabeto)");
    fold("Final Fantasy VII \xe6\x9c\x80\xe9\xab\x98", "Final Fantasy VII ?");
    fold("quebrado \xc3", "quebrado ?");
    char small[8]; names_fold("abcdefghijkl", small, sizeof small); eq(small, "abcdefg");     // nunca estoura o buffer

    // JSON de API
    js("{\"id\":\"01007EF00011E000\",\"name\":\"The Legend of Zelda\\u2122: Breath of the Wild\"}", "name", "The Legend of Zelda: Breath of the Wild");
    js("{ \"name\" : \"A \\\"quoted\\\" B\", \"id\": \"x\" }", "name", "A \"quoted\" B");
    js("{\"name\":\"Pok\\u00e9mon\",\"id\":\"1\"}", "name", "Pokemon");
    js("{\"name\":\"Jogo \\ud83c\\udfae Fun\"}", "name", "Jogo ? Fun");                          // par substituto (emoji)
    js("{\"description\":\"tem \\\"name\\\": \\\"falso\\\" dentro\",\"name\":\"real\"}", "name", "real");
    js("{\"id\":\"1\"}", "name", NULL);
    js("{\"name\": 5}", "name", NULL);
    js("{\"name\":\"nao fecha", "name", NULL);
    js("", "name", NULL);

    // cache
    names_cache_clear();
    names_cache_put(0x0100000000010000ULL, NAME_OK, "Undertale", 1000);
    names_cache_put(0x0100000000020000ULL, NAME_NOTFOUND, NULL, 1000);
    names_cache_put(0x0100000000010000ULL, NAME_OK, "Undertale 2", 1001);                  // atualiza, nao duplica
    char o[64];
    assert(names_cache_save(FIXTURE_DIR "/names.tsv") == 0);
    names_cache_clear();
    assert(names_cache_get(0x0100000000010000ULL, 1002, 100, o, sizeof o) == NAME_UNKNOWN);
    assert(names_cache_load(FIXTURE_DIR "/names.tsv") == 0);
    assert(names_cache_get(0x0100000000010000ULL, 1002, 100, o, sizeof o) == NAME_OK); eq(o, "Undertale 2");
    assert(names_cache_get(0x0100000000020000ULL, 1050, 100, o, sizeof o) == NAME_NOTFOUND);   // dentro do prazo
    assert(names_cache_get(0x0100000000020000ULL, 1200, 100, o, sizeof o) == NAME_UNKNOWN);    // expirou: pesquisar de novo
    assert(names_cache_get(0x0100000000999999ULL, 1002, 100, o, sizeof o) == NAME_UNKNOWN);
    assert(names_cache_load(FIXTURE_DIR "/nao_existe.tsv") != 0);

    // varredura de titledb (objeto por nsuId): strings com {}[] e aspas, id antes/depois do nome, aninhados
    write_file(FIXTURE_DIR "/db_obj.json",
        "{\n"
        " \"70010000000185\": {\"id\": \"0100000000010000\", \"name\": \"Undertale\", \"description\": \"jogo {com} chaves, \\\"aspas\\\" e [colchetes]\", \"screenshots\": [\"a\",\"b\"], \"numberOfPlayers\": 1},\n"
        " \"70010000000186\": {\"name\": \"Pok\\u00e9mon\\u2122 Sword\", \"bannerUrl\": \"http://x/{y}\", \"id\": \"0100ABF008968000\", \"extra\": {\"id\": \"0100000000099999\", \"name\": \"ANINHADO\"}},\n"
        " \"70010000000187\": {\"id\": \"0100000000030000\", \"iconUrl\": null, \"rating\": 10},\n"
        " \"70010000000188\": {\"id\": \"0100000000040000\", \"name\": \"Meteor \\u30c9\\u30e9\"},\n"
        " \"70010000000189\": {\"id\": \"0100000000010000\", \"name\": \"DUPLICADO\"},\n"
        " \"70010000000190\": {\"id\": \"0100abcd0000e000\", \"name\": \"Minuscula\"}\n"
        "}\n");
    uint64_t want[] = {0x0100000000010000ULL, 0x0100ABF008968000ULL, 0x0100000000030000ULL, 0x0100000000099999ULL,
                       0x0100000000040000ULL, 0x0100000000ABCDEFULL, 0x0100ABCD0000E000ULL};
    char names[7][NAME_LEN]; bool found[7];
    int n = names_scan_titledb(FIXTURE_DIR "/db_obj.json", want, 7, names, found);
    printf("  scan objeto: %d achados\n", n);
    assert(n == 4);
    assert(found[0]); eq(names[0], "Undertale");                                         // o primeiro vale
    assert(found[1]); eq(names[1], "Pokemon Sword");
    assert(!found[2]);                                                                   // sem "name"
    assert(!found[3]);                                                                   // so aparece aninhado
    assert(found[4]); eq(names[4], "Meteor ?");
    assert(!found[5]);
    assert(found[6]); eq(names[6], "Minuscula");                                         // id em minusculas

    // varredura (lista de objetos)
    write_file(FIXTURE_DIR "/db_list.json", "[ {\"id\":\"0100AAAA00000000\",\"name\":\"Lista A\"}, {\"name\":\"Lista B\",\"id\":\"0100BBBB00000000\"} ]");
    uint64_t w2[] = {0x0100BBBB00000000ULL, 0x0100AAAA00000000ULL};
    char n2[2][NAME_LEN]; bool f2[2];
    assert(names_scan_titledb(FIXTURE_DIR "/db_list.json", w2, 2, n2, f2) == 2);
    eq(n2[0], "Lista B"); eq(n2[1], "Lista A");
    assert(names_scan_titledb(FIXTURE_DIR "/nao_existe.json", w2, 2, n2, f2) == -1);

    printf("TESTES DE NOMES PASSARAM (chunk=%d)\n", NAMES_CHUNK);
    return 0;
}
