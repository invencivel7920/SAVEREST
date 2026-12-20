# Restore Saves (homebrew libnx)

Restaura backups no formato `sdmc:/JKSV_PRONTO/<TitleID>/<Nome>_user_<UID8>/`
direto nos saves do Switch: acha o perfil pelo UID, cria o save que falta
(tamanhos vindos da NACP do jogo instalado) e copia os arquivos em blocos de 1 MiB.

## Estado do código (leia antes de usar)

- **Leitor de user.bin testado só com imagens sintéticas** (`tests/make_fixture.py`), feitas a
  partir da documentação do Switchbrew: FAT32 com nomes longos e cadeias não contíguas, AES-XTS
  conferido contra a implementação do Python, partes divididas, extração byte a byte. Nunca
  rodou com um dump real: offsets do cabeçalho e comportamento do console precisam do teste real.
- **Pesquisa online:** o formato da resposta vem da documentação da NLib API v2.0.0
  (`GET /nx/:tid?fields=name`, opcional `lang`, 404 para não encontrado). Foi testada
  só com respostas simuladas (200, 404, erro, abortar após 3 falhas, cache); o caminho
  com libcurl só teve a sintaxe verificada. Não foi chamada de verdade. O serviço é de
  terceiros e pode mudar ou cair; `names.conf` permite outra instância.
- **Testado só em PC**, com a API do Switch simulada (`sh tests/run_tests.sh`):
  manifest, varredura, casamento por UID, retry de `owner_id`, criação e cópia
  (inclusive arquivo de 2,4 MB), "já idêntico", cópia de segurança, verificação e
  os modos simulação/pular/sobrescrever. Inclui seleção de um save específico e
  a listagem de estado de cada backup (perfil, ambiguidade, tamanho).
- **Não foi compilado com o devkitPro nem rodado num Switch.**
- **Conferido contra documentação e exemplos reais de libnx/CardsNX** (não só nx.js):
  `accountListAllUsers`, `accountProfileGet`, `nsGetApplicationControlData` (fonte `Storage`),
  campos da NACP, `FsSaveDataType_Account/Device`, `FsSaveDataSpaceId_User`,
  meta `0x40060`/`Thumbnail`, `available_size = 0x4000`, `flags = 0`,
  `fsdevCommitDevice`/`fsdevUnmountDevice`, e o uso de POSIX em `save:/` após
  `fsdevMountDevice` (ver `switch-examples/fs/save`).
- **Correção de aplicação de ID:** `application_id` do `FsSaveDataAttribute` é sempre o
  **TitleID** (`t->app_id`), e o `save_data_owner_id` da NACP vai separado em
  `FsSaveDataCreationInfo.owner_id`. A versão anterior usava o owner_id como application_id
  (erro nos títulos em que os dois diferem). Confirmado em libnx (`fsOpen_SaveData`,
  `fsCreateSaveDataFileSystem`), switchbrew e CardsNX (`ensureSaveData(titleId, owner_id, ...)`).
- **Correções adicionais:** meta `0x40060`/`Thumbnail` agora também para saves de
  **dispositivo** (antes só para conta; CardsNX aplica a todos exceto bcat), e removido
  `fsFsClose` após `fsdevMountDevice` falhar (o fsdev já fecha o FsFileSystem nesse caso;
  era double-close).
- **Ainda sem confirmação em console:** a criação de saves de **dispositivo**
  nunca testada num console real (o nx.js só cria de perfil), e o `owner_id` para
  jogos específicos em que difere do TitleID. A assinatura de
  `fsDeleteSaveDataFileSystemBySaveDataAttribute` foi confirmada na fonte do libnx
  (`fs.c`: dispatch 28, exige sistema 4.0.0+, `FsSaveDataAttribute` embutido).

## Compilar

**No PC:** instale o devkitPro com o pacote `switch-dev` e rode `make`.
Sai `restore_saves.nro`.

**Pelo GitHub:** crie um repositório, envie estes arquivos, abra a aba *Actions*,
rode *Build NRO* e baixe o artefato `restore_saves`.

Copie o `.nro` para `sdmc:/switch/` e abra pelo hbmenu (modo aplicativo
completo: abra o hbmenu segurando **R** em um jogo).

## Controles

| Botão | Ação |
| --- | --- |
| A | Diagnóstico (só lê) |
| X | Simular tudo (não escreve) |
| Y | **Restaurar tudo** (pede ZL+ZR+A) |
| L | Escolher um título (simular, restaurar ou apagar saves dele) |
| R | Alterna: pular saves que já têm dados / sobrescrever |
| ZR | Alterna o `owner_id` usado ao criar saves |
| ZL | user.bin: ler dump, gerar catálogo, extrair containers |
| B | **Saves por perfil** (a partir do catálogo) |
| - | Saves criados antes da instalação do jogo |
| Stick R | Ajuda (controles, segurança e limites) |
| + | Sair |
| L (dentro de um título) | Escolher **um save específico** para simular/restaurar |

Padrões: **pular** saves com dados, `owner_id` = NACP. Nada é apagado, a não ser
pelo comando `-` na tela de um título (com confirmação). "Sobrescrever" só troca
arquivos de mesmo nome; não remove os que já existiam.

A tela de um título mostra quantos backups são restauráveis. **L** abre a lista
deles com perfil, ambiguidade e tamanho; **A** simula e **Y** restaura só aquele
(save, com confirmação). O menu principal mostra o total de backups e quantos são
restoráveis. Os resumos de simulação/restauração incluem KiB processados e tempo;
a tela de pendentes mostra a data de criação. A extração de containers brutos
pede confirmação antes de escrever no SD.

## user.bin: catálogo, extração e saves antes da instalação (v1.2)

Tecla **ZL** no menu. Coloque o dump da partição USER no SD com "user" no nome
(`sdmc:/user.bin`, ou dividido em `user.bin.00`, `.01`, ...). O app abre o volume FAT32:

- **Direto:** se o arquivo já está em texto plano, não precisa de chave.
- **Com as chaves do console:** se estiver criptografado (AES-128-XTS), usa a BIS key 3
  (e as outras como reserva) de `sdmc:/switch/prod.keys` (do Lockpick_RCM) ou de
  `sdmc:/switch/restore_saves/prod.keys`. As chaves BIS são **do mesmo console** que gerou
  o dump; de outro console nenhuma abre o volume e o app avisa.

Depois de abrir, ele lista `/save`, lê o **cabeçalho de cada save** e grava
`sdmc:/switch/restore_saves/catalog.csv` com: título, UID, tipo (conta/dispositivo),
`owner_id`, tamanhos do save e do journal. Com **Y** copia os containers brutos para
`sdmc:/switch/restore_saves/userbin_saves/` e confere cada um (CRC32 relido + magic DISF).

**O que NÃO faz:** abrir os arquivos que estão *dentro* do container (DISF). A
documentação lista os campos das camadas internas (remap, duplex, journal, IVFC),
mas não diz como encadeá-las; sem uma amostra real para validar, uma implementação
às cegas poderia gerar arquivos errados sem avisar. A cadeia documentada é
RMAP primário → duplex A/B → RMAP de metadados → journal → SAVE FS; o IVFC é
só verificação de integridade (pode ser pulado na leitura). A rota canônica é
`hactool -t save -k prod.keys <container> --outdir out` no PC sobre os `.bin`
extraídos, ou envie uma amostra (um save pequeno + a saída do hactool) para
implementar e testar até bater byte a byte.

### Saves por perfil

Tecla **B** no menu (ou **A** ao final da leitura do user.bin). Para cada save do catálogo o app
identifica **o perfil** e **o jogo** e lista agrupado por perfil:

- **Perfil:** o UID do save é comparado com os perfis do console e aparece o apelido. UIDs que
  não existem neste console aparecem como "Perfil que nao existe neste console" (esses saves
  **não são restaurados**, porque não há perfil para recebê-los). Saves de dispositivo
  ficam num grupo à parte, pois valem para todos os perfis.
- **Jogo:** nome da NACP se o jogo está instalado; senão, o nome vem do prefixo da pasta do
  backup (`Nome_user_XXXXXXXX`); se não houver nem isso, "(sem nome)". O TitleID aparece sempre.
- **Por linha:** tamanho do save, `inst` (jogo instalado) e `bkp` (existe backup em
  `JKSV_PRONTO` para aquele perfil, então dá para restaurar).
- **Navegação:** ◀ ▶ (ou L/R) troca de perfil, ▲ ▼ rola, B volta.

A mesma lista é gravada em `sdmc:/switch/restore_saves/saves_por_perfil.txt`.

### Identificar jogos por pesquisa (v1.4)

Na tela **Saves por perfil**, a tecla **X** descobre o nome dos jogos **não instalados** que
ainda aparecem como "(sem nome)" ou só com o nome da pasta do backup. Ordem dos nomes:
NACP (jogo instalado) > pesquisa > prefixo da pasta do backup > "(sem nome)".

Fontes, nesta ordem:

1. **`titledb.json` local** (opcional). Coloque em `sdmc:/switch/restore_saves/titledb.json` um
   arquivo do [blawar/titledb](https://github.com/blawar/titledb) (`{REGIÃO}.{idioma}.json`,
   por exemplo `BR.pt.json`, renomeado; tem ~69 MB). É lido em fluxo, sem carregar tudo na
   memória, e funciona sem rede. Aceita objeto indexado por nsuId ou lista de entradas.
2. **Consulta online por TitleID** à API NLib (`GET /nx/<TitleID>?fields=name`), uma resposta de
   uns 100 bytes por jogo. **Sai do console só o TitleID.** O serviço é de terceiros e pode
   mudar ou cair: para usar outra instância, crie `sdmc:/switch/restore_saves/names.conf`
   com uma linha `url=https://seu-servidor`.

Detalhes:

- Os resultados ficam em `names.tsv`. Jogo "não encontrado" só é pesquisado de novo após 7
  dias; falha de rede não é guardada; 3 erros seguidos interrompem a pesquisa.
- Os nomes são convertidos para ASCII (acentos removidos, ™/® tirados), porque a fonte do
  console não exibe o resto. Nomes só em outro alfabeto aparecem como "(outro alfabeto)".
- HTTPS: sem `sdmc:/switch/restore_saves/cacert.pem` o certificado **não é verificado**
  (só nomes de jogos passam por ali, e já saem normalizados). Com o arquivo, é verificado.
- **Build:** a rede usa `switch-curl`, `switch-mbedtls` e `switch-zlib` (o workflow instala).
  Sem esses pacotes o app compila normalmente, sem a consulta online; a tela avisa e continua
  valendo o `titledb.json` local.
- A base da NLib indexa jogos base; o que não estiver nela fica sem nome.

### Saves prontos antes de instalar o jogo

O catálogo dá o que falta para criar o save de um jogo que **não está instalado**
(sem NACP): `owner_id` e tamanhos originais. Com o catálogo carregado, **X** (simular) e
**Y** (restaurar) passam a incluir jogos não instalados que tenham backup: o save é criado
e preenchido agora, e já está lá quando o jogo for instalado.

- Os ids do save vêm do save original (catálogo); os tamanhos, da NACP quando o jogo
  está instalado, senão do catálogo.
- Cada save criado assim entra em `pending.csv`. A tecla **-** mostra a situação: aguardando
  instalação, ou, depois de instalar, se `owner_id` e tamanho conferem com a NACP.
- **Não confirmado em console:** que o sistema aceita criar save para um título sem registro
  de instalação. Se recusar, o erro (`rc=...`) aparece na tela e no log.

## Proteções (v1.1)

- **Cópia de segurança automática:** antes de sobrescrever um save que já tem dados,
  o conteúdo atual vai para `sdmc:/switch/restore_saves/undo/<TitleID>/<pasta>_<hora>/`.
  Se essa cópia falhar, o save não é alterado.
- **Verificação:** depois de copiar, confere se todo arquivo existe no save com o
  mesmo tamanho; só então faz o commit. Qualquer falha descarta a escrita.
- **"Já idêntico":** se o save já contém exatamente o backup (comparação byte a byte),
  nada é escrito. Dá para rodar de novo sem refazer o que já foi restaurado.
- **Progresso** `[n/total]` na tela e rotação do log (acima de 1 MiB vira `log.old.txt`).

## Como casa backup e perfil

1. Se o `manifest.csv` (em `JKSV_PRONTO/` ou em `switch/restore_saves/`) tiver o UID
   completo (32 hex) da pasta, compara com o UID de cada perfil em 3 ordens de bytes.
   O leitor não depende da ordem das colunas: procura um campo de 32 hex e um campo
   que contenha `..._user_<UID8>`.
2. Se não casar, usa o sufixo `<UID8>` em 4 variantes (ordem de memória, palavra
   invertida, `uid[0]`, `uid[1]`).
3. Casar com 0 ou com 2+ perfis = o backup é pulado e vai para o log.
4. Sufixo `00000000` = save de dispositivo (Splatoon 2, Smash, MK8).

O diagnóstico mostra, por perfil, quantos backups casaram em cada regra. Se
nenhum casar, os UIDs não são os originais: não restaure.

## Plano de teste (do mais seguro ao mais amplo)

0. **ZL (user.bin).** Veja se o volume abre e se "estrutura interna reconhecida" é N de N.
   Se for 0 de N, minha leitura do cabeçalho não bate com o seu dump: não use o catálogo e
   me envie a tela. Compare também a contagem de saves com o esperado.
1. **B → X (identificar jogos).** Confira se os nomes aparecem e se, sem Wi-Fi, o app avisa em vez de travar.
1. **A (diagnóstico).** Confira apelido × quantidade de backups por perfil.
2. **X (simular tudo).** Veja o que seria criado/restaurado.
3. **Um título pequeno** (ex.: Undertale): L → título → Y. Abra o jogo e confira.
   Se o jogo não carregar o save criado: `-` para apagar, **ZR** para outro
   `owner_id`, e repita.
4. Um título grande (TOTK/BOTW), para validar o tamanho do save.
5. Um save de dispositivo (Smash ou MK8).
6. Todos os perfis e títulos, **depois de** backup dos saves atuais com o Checkpoint.

## Testes

`sh tests/run_tests.sh` compila a lógica com `gcc` do PC e roda os cenários (os do user.bin
precisam de `python3` com o módulo `cryptography`; sem ele são pulados). Inclui a
seleção de um save específico e a listagem de estado de cada backup. O workflow
executa isso antes do `make` (sem bloquear o build).

## Log

`sdmc:/switch/restore_saves/log.txt` (acumula): título, perfil, ação
(criado, restaurado, pulado, erro) e o código de retorno (`rc=0x... mod/desc`).
