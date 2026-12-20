# Pesquisas e verificação função por função

Documentação de como o Switch guarda saves, o que é o `user.bin`, a criptografia e a
verificação aprofundada de cada função do código. Fonte principal: Switchbrew
(Flash Filesystem, Savegames, Filesystem services), libnx (fs.c/fs_dev.c/fs.h),
switch-examples (`fs/save`), hactool (`save.h`/`save.c`) e CardsNX.

---

## 1. Onde os saves são (sistema de saves)

- A partição **USER** da NAND (GUID `2B777F63-…`, offset `0xA7800000`, ~26 GB) é um
  **FAT32** e contém tudo do usuário:
  ```
  USER/
    save/        <- saves de aplicações (containers, um por saveID)
    saveMeta/    <- metadados dos saves
    Contents/    <- NCAs instalados
    temp/
  ```
  Cada conta tem seu próprio saveimage; "save common" é outro. Saves de **sistema**
  (SystemSaveData) ficam na partição SYSTEM, não na USER.
- O app lê dois "mundos" distintos:
  1. **Restauração normal**: abre o save pelo console via `fsOpen_SaveData`/`fsOpen_DeviceSaveData`
     (`application_id`=TitleID, `uid`=perfil ou 0 p/ dispositivo), monta em `save:/` com
     `fsdevMountDevice` e copia os arquivos do backup (`sdmc:/JKSV_PRONTO/…`) para lá.
  2. **Catálogo a partir de `user.bin`**: lê a partição USER crua (decriptada), lista
     `/save/<saveID>` (containers DISF) e extrai metadados/bruto para "Saves por perfil"
     e para semear saves de jogos ainda não instalados.

## 2. `user.bin` = partição USER criptografada

- A partição USER é **AES-XTS** com a **BIS key 3** (as outras keys 0–2 entram como
  reserva). Chaves console-únicas (prod.keys / Lockpick_RCM).
- **XTS não padrão da Nintendo**: unidade de **0x4000** bytes (não 512), índice de
  setor **big-endian**, `T0 = AES_enc(tweak_key, sector_index_be)`, depois por bloco de
  16 B: `xor tweak → AES_dec(data_key) → xor tweak`, e o tweak multiplica por `α`
  (GF(2^128), redução `0x87`). O código (`xts_decrypt_sector`/`xts_mul_alpha`) faz
  exatamente isso.
- **Metade da chave**: os 64 hex de `bis_key_XX` (32 B) dividem em 32 hex
  (16 B) para a data/crypto key e 32 hex (16 B) para a tweak key. Isso é
  consistente com a fixture (cifrada com `cryptography` XTS e decifrada pelo
  app, round-trip ok) e com o HacDiskMount. **Ainda não validado com dump real**
  (limitação conhecida do README).
- O volume decifrado é FAT32 (setor 512, cluster 0x4000 = 1 unidade XTS, alinhado).
  O leitor (`fat_probe`/`fat_iter`/`fat_read_at`) trata nomes longos (LFN), cadeias
  não contíguas e arquivos divididos (`user.bin.00/.01/…`).

## 3. Container de save (DISF)

Dentro de `/save/<saveID>` (nome = 8 bytes do saveID em hex) há um **container DISF
0x4000 de cabeçalho + dados**. Os containers são **plaintext** (só a partição USER é
XTS; depois de decriptar, o conteúdo é legível). Estrutura:

- `0x000` CMAC-AES (0x10) sobre o header DISF — **o app NÃO verifica**.
- `0x100` DISF (layout: remap/duplex/journal/IVFC/save/extra).
- `0x300` DPFS (duplex), `0x344` IVFC (integridade/hash), `0x408` JNGL (journal),
  `0x608` SAVE, `0x650/0x690` RMAP (remap), `0x6D8`/`0x8D8` Extra data A/B (0x200 B).
- Extra data: `SaveDataAttribute` (0x00–0x37: application_id, uid, system_id, type,
  rank, index), owner_id (0x40), timestamp (0x48), flags (0x50), data_size (0x58),
  journal_size (0x60), commit_id (0x68). Dois headers (0x0 e 0x4000) para commit/rollback;
  o app escolhe o de maior `commit_id`.
- **Interior (a partir de ~0x8000)**: remap + duplex + journal + IVFC (cadenas de hash).
  O app **não decifra/abraça o interior** — só extrai o container bruto. Por isso o README
  recomenda hactool no PC sobre os `.bin` extraídos. (Risco: sem amostra real, a
  cadeia interna não é validada byte a byte.)

## 4. Como o app restaura / cataloga (coerência com a pesquisa)

- Restaurar: `fsCreateSaveDataFileSystem` (se não existe) com `available_size=0x4000`,
  `meta=0x40060/Thumbnail`, `owner_id` (NACP ou TitleID), `application_id=TitleID`;
  depois `fsOpen*` + `fsdevMountDevice("save")` + cópia dos arquivos do backup +
  `fsdevCommitDevice`. Verificado que POSIX em `save:/` funciona após `fsdevMountDevice`
  (exemplo `switch-examples/fs/save`) e que o fsdev fecha o fs no mount-falha/unmount.
- Catálogo (`user.bin`): `ub_scan` lê os containers e extrai tid/uid/type/owner/tamanhos/
  commit; `ub_extract` copia o container bruto (com CRC32 + re-leitura). Não abre o
  interior DISF (por design).

## 5. Verificação função por função (lógica confere?)

### userbin.c
| Função | Verificação | Status |
|---|---|---|
| `raw_read`/`blk_get`/`vol_read`/`xts_decrypt_sector`/`xts_mul_alpha` | XTS 0x4000, tweak big-endian, α=0x87; cache de 16 blocos; partes `.00/.01`. Fixture confere contra `cryptography`. | OK (sintético) |
| `fat_probe`/`fat_valid`/`fat_next`/`fat_iter` (LFN, 0x0F, 0xE5, labels, `.`/`..`) | FAT32 padrão; LNF com checksum e sequência; ignora dirs em `scan_cb`. | OK |
| `fat_read_at` | soma clusters até o offset; valida cadeia. | OK |
| `ub_parse_keys` | `bis_key_00..03`, 64 hex; ignora `header_key` (não usado no XTS de partição). | OK |
| `ub_open` | tenta texto plano; senão keys na ordem 3,2,1,0, dividindo data(16)/tweak(16); valida por `fat_probe`. | OK (half-order = real dump pendente) |
| `ub_scan` | lista `/save`, pega 16-hex, lê headers 0x0/0x4000, escolhe maior `commit_id`, valida magics (layout_ok). Skips <0xAD8/lixo. | OK |
| `parse_extra` | offsets 0x00/0x08/0x18/0x20/0x22/0x40/0x58/0x60/0x68; limites 16 GiB; recusa tid==0&&sys==0. Confere com Switchbrew. | OK |
| `ub_extract` | copia cluster a cluster, CRC32, checa DISF em 0x100, re-lê e confere tamanho+CRC, remove em falha. | OK |
| `cat_save`/`cat_load` | CSV 11 colunas, round-trip (header ignorado no load por sscanf falhar). | OK |

### main.c
| Função | Verificação | Status |
|---|---|---|
| `scan_backups`/`match_profile`/`uid_full_repr`/`uid_suffix_cand` | varre `JKSV_PRONTO/<tid>/<pasta>`, casa UID em 3+4 representações; 0 ou 2+ perfis = pula. | OK (testado) |
| `title_get`/`title_add_backup` | realloc crescente, `g_titles` atualizado. | OK |
| `load_title_info` | NACP por TitleID; `app_id=TitleID`, `owner_id=NACP`, tamanhos/NACP; falha→não instalado + catálogo. | OK |
| `apply_catalog` | **corrigido**: instalado mantém NACP; catálogo só preenche não instalados (seed). `app_id` sempre TitleID. | OK (corrigido+testado) |
| `owner_for`/`fill_attr`/`create_save_try` | `application_id=TitleID`, `owner_id` separado (NAPC→TitleID→0), meta 0x40060/Thumbnail (inclui dispositivo), `available=0x4000`, retry 3 owners. | OK (corrigido+testado) |
| `delete_save` | `fsDeleteSaveDataFileSystemBySaveDataAttribute(SPACE_USER,&attr)`. Assinatura confirmada na fonte do libnx `nx/source/services/fs.c`: dispatch 28, exige sistema 4.0.0+, struct `FsSaveDataAttribute` embutido. | OK (fonte); runtime em console real |
| `restore_one` | abre/cria, monta, "idêntico"→pula, "pular"→pula, undo antes de sobrescrever, copia, verifica tamanhos, commit, desmonta. Sem double-close (fsdev fecha no falha/unmount). | OK |
| `make_undo` | copia o save montado (só o título atual) para `undo/<tid>/<dir>_<hora>/`. | OK |
| `tree_stats`/`copy_tree`/`tree_contains`/`files_equal`/`dir_nonempty` | cópia verifica-tamanho/profunda; "idêntico" byte a byte; buffers globais não aninhados. | OK |
| `pending_add/load/status` | CSV sem header; coluna4=application_id, col5=owner; status vs NACP (owner/tamanho). Renomeado save_id→app_id. | OK |
| `pv_build`/`pv_report`/`collect_unresolved`/`online_identify`/`names_cache_*` | agrupa por perfil (conhecido/inexistente/dispositivo), ordena por TitleID, prioridade NACP>pesquisa>pasta, cache 7 dias, aborta após 3 erros. | OK (testado) |
| `names_fold`/`names_json_string`/`names_scan_titledb` | UTF-8→ASCII (tabela corrigida), JSON com escapes/sufixos, varredura em fluxo do titledb (objeto/lista, aninhado ignorado). | OK (testado) |
| `http_get`/`on_data` | libcurl; **truncamento agora detectado** (não silencioso); sem cacert desliga verificação (documentado). | OK |

## 6. Riscos reais (a validar no console / com dump real)

1. **Ordem das metades da chave** (data/tweak) — consistente com fixture+cryptography+HacDiskMount; validar com `user.bin` real.
2. **Offsets do cabeçalho/comportamento do console** no dump real (README já adverte).
3. **`fsDeleteSaveDataFileSystemBySaveDataAttribute`** — assinatura confirmada em
   libnx `nx/source/services/fs.c` (dispatch 28, `[4.0.0+]`, struct embutido).
   Restam: criação de save de dispositivo em console real e `owner_id` de jogos
   em que difere do TitleID.
4. **Criação de save de dispositivo** em console real (nx.js só cria de perfil).
5. **Interior DISF** (remap/duplex/journal/IVFC) não é implementado — usar hactool no PC ou validar com amostra.
6. **`owner_id` de catálogo vs NACP** — resolvido (instalado usa NACP), mas jogos onde owner≠TitleID precisam de teste real.

---

## 7. Pesquisas adicionadas em 2026-12-20

### 7.1 NLib API v2.0.0
- Documentação da API (`api.nlib.cc/nx/`): `GET /nx/:tid?fields=name` (ou
  `name,description,...`), `lang` opcional, `id` sempre incluído, 200/404/500.
  A chamada do app (`/nx/<tid>?fields=name`, 50 ms entre consultas, cache de 7 dias
  para "não encontrado", abort após 3 erros) bate com o contrato publicado.
- A API foi reescrita em v2.0.0 (out/2025) e é de terceiros; pode mudar/cair.
  Por isso o app mantém `titledb.json` local e `names.conf` para outra instância.

### 7.2 `fsDeleteSaveDataFileSystemBySaveDataAttribute`
- Fonte `nx/source/services/fs.c`:
  ```c
  Result fsDeleteSaveDataFileSystemBySaveDataAttribute(FsSaveDataSpaceId save_data_space_id, const FsSaveDataAttribute* attr) {
      if (hosversionBefore(4,0,0)) return MAKERESULT(Module_Libnx, LibnxError_IncompatSysVer);
      const struct { u8 save_data_space_id; FsSaveDataAttribute attr; } in = { (u8)save_data_space_id, *attr };
      return _fsObjectDispatchIn(&g_fsSrv, 28, in);
  }
  ```
- Confirma: dispatch 28, `SPACE_USER` = 1, exige system >= 4.0.0, e o app já
  monta `FsSaveDataAttribute` com `application_id = TitleID` e `uid` separado.

### 7.3 Interior DISF (para trabalho futuro, não implementado)
- Artigo "Extracting Switch Saves from an emuMMC Image..." (2026-09-16) descreve a
  cadeia: RMAP primário → duplex A/B (bitmap escolhe a cópia viva) → RMAP de
  metadados → journal (WAL) → SAVE FS (FAT/diretório/tabela de arquivos).
- O IVFC é uma árvore de hashes de integridade; na leitura pode ser pulado
  (não altera o dado), o que simplifica o unpack.
- O app para no container bruto de propósito. Implementar o interior exige validar
  com um container real e o hactool; sem isso, o risco de gerar arquivos errados
  sem avisar é alto. Rota recomendada: extrair com o app, unpackar no PC com
  hactool, e só então considerar implementar no app.

### 7.4 XTS / FAT32
- O mesmo artigo confirma unidade de 0x4000, índice big-endian e cluster = unidade
  (32 setores de 512), o que valida o `xts_decrypt_sector`/`fat_read_at` do app.
  Ainda falta validar com um `user.bin` real (ordem das metades da chave BIS e
  offsets de cabeçalho).

## Fontes
- Switchbrew: Flash Filesystem (partições/USER/BIS key 3/XTS 0x4000/tweak big-endian), Savegames (DISF/Extra data/CMAC), Filesystem services.
- libnx: `nx/source/services/fs.c`, `nx/source/runtime/devices/fs_dev.c` (fecha fs no falha/unmount), `include/switch/services/fs.h`.
- switch-examples: `fs/save/source/main.c` (POSIX em `save:/` após `fsdevMountSaveData`).
- hactool: `save.h`/`save.c` (mágicas DISF/DPFS/JNGL/SAVE/RMAP/IVFC, interior).
- CardsNX: `ensureSaveData` (application_id=titleId, owner_id separado, meta 0x40060/Thumbnail).
- NLib API v2.0.0 (`api.nlib.cc/nx/`, docs e ghost-land/Nlib-API): `/nx/:tid?fields=...`.
- libnx `nx/source/services/fs.c` (`fsDeleteSaveDataFileSystemBySaveDataAttribute`, dispatch 28).
- Time Friend, "Extracting Switch Saves from an emuMMC Image..." (2026-09-16): XTS 0x4000/big-endian,
  FAT32 cluster=0x4000, cadeia RMAP/duplex/journal/SAVE FS e IVFC só verificação.
- GBATEXT/NxNandManager: bis_key layout (crypto upper / tweak lower), partições XTS.