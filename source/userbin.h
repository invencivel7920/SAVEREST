// Leitura de um dump da particao USER do Switch (user.bin): volume FAT32, opcionalmente
// criptografado com AES-128-XTS (BIS key), e catalogo dos saves em /save.
//
// Escopo: le o CABECALHO de cada save (atributos, owner_id, tamanhos) e copia o container
// bruto. NAO le os arquivos de dentro do container (DISF).
#pragma once
#include <switch.h>
#include <stdbool.h>

typedef struct {
    u64  tid;            // application_id do SaveDataAttribute
    u8   uid[16];        // user id, na ordem de memoria (igual a AccountUid)
    u8   type;           // 0 sistema, 1 conta, 2 bcat, 3 dispositivo, 4 temp, 5 cache, 6 bcat sistema
    u16  index;
    u64  save_id;        // nome do arquivo em /save
    u64  owner_id;
    s64  data_size, journal_size;
    u64  commit_id;
    u64  file_size;
    u32  file_cluster;   // transitorio: valido so logo apos ub_scan
    bool layout_ok;      // DPFS/IVFC/JNGL/SAVE/RMAP nos offsets documentados
} CatEntry;

typedef struct Vol Vol;

// Chaves BIS de um prod.keys: bis_key_00..03 (64 hex cada). Retorna 0 se leu o arquivo.
int  ub_parse_keys(const char* path, u8 bis[4][32], bool have[4]);

// Abre user.bin (ou user.bin.00 + .01 ...). Tenta sem criptografia e depois com as chaves
// de keys_paths (lista terminada em NULL). 0 = ok; senao err descreve o motivo.
int  ub_open(Vol** out, const char* path, const char* const* keys_paths,
             char* info, size_t ninfo, char* err, size_t nerr);
void ub_close(Vol* v);

// Lista /save e preenche o catalogo (saves com cabecalho DISF valido). 0 = ok.
int  ub_scan(Vol* v, CatEntry** out, int* n, int* total_files, char* err, size_t nerr);

// Copia o container bruto para dst e confere (CRC32 lido de volta + magic DISF). 0 = ok.
int  ub_extract(Vol* v, const CatEntry* e, const char* dst, unsigned* crc_out, char* err, size_t nerr);

int  cat_save(const char* path, const CatEntry* c, int n);
int  cat_load(const char* path, CatEntry** out, int* n);
