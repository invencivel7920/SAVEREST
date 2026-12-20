// Nomes de jogos por TitleID: normalizacao, leitura de JSON, cache em disco e busca em
// um titledb.json local (formato blawar/titledb: objetos com "id" e "name").
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define NAME_LEN 64

typedef enum { NAME_UNKNOWN = 0, NAME_OK = 1, NAME_NOTFOUND = 2 } NameStatus;

// UTF-8 -> ASCII sem acentos (a fonte do console nao exibe o resto). Remove TM/R/C.
void names_fold(const char* utf8, char* out, size_t n);

// Valor string de "key" em um JSON pequeno (resposta de API), ja decodificado e normalizado.
bool names_json_string(const char* json, size_t len, const char* key, char* out, size_t n);

// Cache em arquivo: "TID<TAB>ok|nf<TAB>quando<TAB>nome". "nf" (nao achado) expira apos retry_secs.
int        names_cache_load(const char* path);
int        names_cache_save(const char* path);
void       names_cache_clear(void);
NameStatus names_cache_get(uint64_t tid, long now, long retry_secs, char* out, size_t n);
void       names_cache_put(uint64_t tid, NameStatus st, const char* name, long now);

// Varre em fluxo um JSON grande (objeto ou lista de entradas com "id" e "name").
// found[i] = true e names[i] preenchido para cada tids[i] achado. Retorna quantos, ou -1 sem arquivo.
int names_scan_titledb(const char* path, const uint64_t* tids, int nt, char (*names)[NAME_LEN], bool* found);
