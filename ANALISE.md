# Auditoria de código — pesquisas e achados

Revisão por parte do código, com pesquisa em libnx / switchbrew / switch-examples /
CardsNX. Legenda: **Correção** = já aplicada e testada; **Verificar** = plausível,
precisa de teste real no console; **Falso alarme** = pesquisa mostrou que o código
está correto.

## main.c

| # | Parte | Achado | Status |
|---|-------|-------|--------|
| 1 | `fill_attr` / `load_title_info` / fsOpen | `application_id` usava `save_data_owner_id` (NACP) em vez do TitleID. libnx `fsOpen_SaveData(out, application_id, uid)` e CardsNX (`ensureSaveData(titleId, owner_id, ...)`) usam o **TitleID** como application_id e o owner_id separado em `CreationInfo.owner_id`. Bug nos títulos em que os dois diferem. | **Correção** → `Title.app_id = TitleID`, owner_id separado |
| 2 | `create_save_try` meta | Saves de **dispositivo** eram criados com `meta` zerado (size 0/type 0). CardsNX aplica `0x40060`/`Thumbnail` a todos exceto bcat (o app nunca cria bcat). | **Correção** → meta aplicada também a dispositivo |
| 3 | `restore_one` mount error | `fsFsClose(&fs)` após `fsdevMountDevice` falhar = double-close: o fsdev já fecha o FsFileSystem no `_fsdevMountDevice` de falha (fonte libnx `fs_dev.c`). | **Correção** → removido `fsFsClose` nesse caminho |
| 4 | Acesso POSIX a `save:/` (`copy_tree`, `tree_contains`, `files_equal`, `make_undo`) | Suspeita de que `save:/` não é acessível via POSIX. **Falso alarme**: após `fsdevMountDevice`, o devoptab de "save" permite stdio (`opendir`/`fopen`/`stat`), como no exemplo `switch-examples/fs/save`. Além disso, um save é montado por vez, então `make_undo` copia só o save do título (não todos). | **Falso alarme** |
| 5 | `tree_contains` comparação de tipo | Suspeita de confusão dir/arquivo. Re-leitura: o ramo `else if (S_ISDIR(st.st_mode) || tamanhos diferentes)` só é atingido quando a origem **não** é diretório, e aí destino-dir é rejeitado — correto. | **Falso alarme** |
| 6 | Caminho "abrir save recém-criado" falha | Retorna erro sem fsFsClose/unmount. Reavaliação: se o `fsOpen_SaveData` de reabertura FALHA, o `FsFileSystem` não é válido (não fechar é correto); se abre, segue para o mount. Sem vazamento de fs válido. | **Falso alarme** (OK) |
| 7 | `apply_catalog` | Sobrescreviam `owner_id`/tamanhos de título **instalado** com os do catálogo (save antigo/pre-update). Instalado deve usar a NACP; catálogo só para não instalados (seed). | **Correção** → instalado mantém NACP; catálogo só em não instalados. Testado. |
| 8 | `fsDeleteSaveDataFileSystemBySaveDataAttribute(SPACE_USER, &attr)` | Assinatura confirmada na fonte do libnx `fs.c` (dispatch 28, >= 4.0.0, struct embutido). | OK (fonte); runtime em console real |

## userbin.c (leitor user.bin)

| # | Parte | Achado | Status |
|---|-------|-------|--------|
| 9 | `parse_extra` offsets | Conferido contra Switchbrew "Savegames": Extra data A/B em `0x6D8`/`0x8D8`; SaveDataAttribute em `0x00` (application_id `0x00`, uid `0x08`, system_save_data_id `0x18`, type `0x20`, index `0x22`), owner_id `0x40`, data_size `0x58`, journal_size `0x60`, commit_id `0x68`. Código bate. | OK |
| 10 | Seleção "melhor" extra | Escolhe o extra com maior `commit_id` entre A e B (rollback). Correto. | OK |
| 11 | `xts_decrypt_sector` | XTS AES-128, tweak = setor big-endian cifrado com a tweak key; teste sintético (make_fixture.py) confere contra Python `cryptography`. | OK (sintético) |
| 12 | FAT32 / LFN | Suporta nomes longos, cadeias não contíguas, partes `.00/.01`. Testes sintéticos. | OK (sintético) |
| 13 | `ub_scan` limits | `data_size <= 1<<34` (16 GiB), `journal_size >= 0`. Sanidade razoável. | OK |

## names.c

| # | Parte | Achado | Status |
|---|-------|-------|--------|
| 14 | `LATIN1_FOLD` | Tabela estava com casos errados (Ø→'o', Ù/Ú/Û/Ü→minúscula) e faltavam Þ/þ. | **Correção** → tabela e casos `0xDE/0xFE→TH` |
| 15 | `names_json_string` / `names_scan_titledb` | Parser de fluxo; testes cobrem aspas, `{}`/`[]` em strings, substitutos, aninhados, id minúsculo, lista vs objeto. | OK |
| 16 | Cache `names.tsv` | "nf" expira em 7 dias; erro de rede não é persistido. Testes. | OK |

## http.c

| # | Parte | Achado | Status |
|---|-------|-------|--------|
| 17 | `on_data` truncamento | Resposta maior que o buffer era truncada em silêncio; JSON truncado poderia ser aceito. | **Correção** → detecta e retorna erro |
| 18 | Sem `cacert.pem` | Desativa verificação de certificado (documentado; só nomes saem). | OK (decisão documentada) |
| 19 | `http_init`/`http_exit` | Não checa retorno de `nifmInitialize`/`socketInitializeDefault`; `http_exit` é idempotente (`g_ready`). | OK (baixo) |

## Makefile

| # | Parte | Achado | Status |
|---|-------|-------|--------|
| 20 | `INCLUDES := include` | Apontava para pasta inexistente. | **Correção** → vazio |
| 21 | Flags | Só `-Wall`; adicionado `-Wextra` (sem `-Werror` para não quebrar build do console). | **Correção** |

## Testes adicionados nesta rodada
- Instalado com entrada no catálogo mantém `owner_id`/tamanhos da NACP (antes sobrescrevia).
- Criação de save de **dispositivo**: `application_id = TitleID` e `meta 0x40060/Thumbnail`.
- Renomeio `PendRec.save_id → app_id` (a coluna 4 do `pending.csv` é o application_id/TitleID).
- Seleção de saves: `backup_info` (perfil conhecido, sem perfil, ambiguidade por UID duplicado,
  dispositivo, tamanho) e `restore_indices` restaurando só o backup escolhido (contando `bytes`).
- Pesquisas: NLib API v2.0 (`/nx/:tid?fields=name`), fonte do libnx para o delete e cadeia
  interior DISF (RMAP → duplex → RMAP meta → journal → SAVE FS; IVFC só verificação).

## Fontes das pesquisas
- libnx `nx/source/services/fs.c`, `nx/include/switch/services/fs.h` (`fsOpen_SaveData`,
  `fsCreateSaveDataFileSystem`, structs `FsSaveDataAttribute/CreationInfo/MetaInfo`).
- libnx `nx/source/runtime/devices/fs_dev.c` (`_fsdevMountDevice` fecha o fs em falha;
  `_fsdevUnmountDeviceStruct` fecha no unmount).
- switchbrew Wiki "Savegames" (layout DISF/Extra data) e "Filesystem services".
- switch-examples `fs/save/source/main.c` (POSIX em `save:/` após `fsdevMountSaveData`).
- CardsNX `projects/daemon/src/app_manager.cpp` (`ensureSaveData`: application_id=titleId,
  owner_id separado, meta 0x40060/Thumbnail para todos exceto bcat, available 0x4000).