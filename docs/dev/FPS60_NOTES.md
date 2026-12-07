# Notas de engenharia reversa — 60 FPS (T021/T022)

Endereços do executável **traduzido** (`SLPS_031.70` após o patch v1.1). `$gp = 0x800B6C5C` (definido em `0x8001405C`).
Tudo foi visto em RAM de um savestate na casa do protagonista (vista 3D), com as ferramentas de `tools/dev/`.

## Laço principal (`0x800141BC`)

Ordem por volta: controle `0x80018D44` → início do quadro `0x8001A54C` → tarefas `0x8001847C` → fila do CD
`0x80019958` → `DrawSync(0)` `0x80092AF8` → `VSync(2)` `0x80080A2C` → remoção de tarefas mortas `0x800186A0` →
liberação diferida `0x80040788` → envio do quadro `0x8001A610` → troca de buffer `0x80021CB0`.

## Tarefas

- Pool em `0x800B7510`, 128 vagas de `0x40` bytes; lista a partir de `*(*($gp+0x764))`, próximo em `+0x14`,
  sentinela com `+0x14 = -1`. Callback: `+0x08` se `+0x20 == 1`, senão `+0x00` (com `+0x20 == 1` e `+0x08 == 0`
  a tarefa está dormindo). `+0x28 == 2`: em remoção (2 passos de atraso).
- O passe de desenho do executor (tipos 1..10, jump table `0x8001033C`) **não é usado** nas cenas vistas
  (tipo 0 em todas): todo o desenho acontece dentro da lógica das tarefas. Por isso as voltas intermediárias
  não podem rodar só o desenho (tentativa descartada: tela título piscando preto).
- Tarefas ativas na vista 3D (casa): `800142A4` (raiz), `800143DC`, `80028714` (campo, dados `*($gp+0x7A8)`),
  `800389C4`, `80038F64`, `80039698`, `800687FC`, `80037C04`, `8004461C`, `80025504`, `800228D8`, `80022C98`,
  `80022F6C`, `80023AB8`, `800232C8`, `800246B0`. Tela título: `80117F78`, `80119434`, `8011ABF8` (overlay).

## Vista 3D — giro

Estrutura do campo `B = *(0x800B7404)` (`= *($gp+0x7A8)`; `0x8014EE78` no savestate).

| Campo | Significado |
|---|---|
| `B+0x82` | ângulo da câmera (4096 = 360°) |
| `B+0x5B7E` | direção-alvo (pula ±1024 no início do giro) |
| `B+0x5B86` | ângulo-base do giro |
| `B+0x5BA0` | velocidade do giro (128 por passo) |
| `B+0x5BA2` | quanto falta (896 → 0, −128 por passo) |
| `B+0x5BA4` | quanto já girou |
| `B+0x5BC0` | contador da pausa após o giro (1 → 5, depois libera) |

Função de giro `0x800309A4` (`a0` = sentido ±1): se a pausa é 0, falta −= velocidade, girado += velocidade×sentido,
ângulo = base + girado; quando falta ≤ 0, pausa = 1; com pausa > 0, pausa++; com pausa ≥ 5, fecha o giro (normaliza o
alvo, base = ângulo = alvo). Medido: 8 passos de giro + pausa de 3–4 passos.

## Vista 3D — andar e máquina de movimento

O passo do movimento é `0x8003102C` (chamado pela tarefa de campo em `0x8002872C` e por ~36 scripts de evento). Por estado:
espera `B+0x5BB0` (contagem regressiva) · modo de trajeto (`B+0x5BB4` bit 0, `0x8002D100`) · subestados temporizados
`B+0x5BA6` ∈ {3,4,6} (`0x80030690`) · andar nos eixos `0x80030E90`/`0x80030CF4` (posição `B+0x48`/`B+0x50`, soma
`B+0x5BA0` por passo até 1000, depois pausa `B+0x5BC0`) · giro `0x800309A4` · deslocamento por fases `B+0x5BA8`
(`0x80030798`). Início do andar em `0x8003131C` (velocidade 100, 200 correndo); início do giro `0x80031370`
(128; 256 em giros de 180°/modos 6–8).

## Conversão para 60 (feita, 2026-12-02)

- **Portão por cena:** no começo de cada volta, se a tarefa de campo está com o callback `0x80028714` (andando na vista
  3D), a volta inteira é um passo do jogo. Com menu aberto o callback vira `0x80028904` e o portão desliga (menus seguem
  o comportamento original até serem convertidos).
- **Movimento** (gancho em `0x8003102C`): nos estados guiados por distância, cada volta usa metade da velocidade
  (ímpar dividido exato: 15 → 8 + 7), restaurada depois, a não ser que o passo defina outra; nos estados guiados por
  tempo (pausa, espera, subestados 3/4/6, trajeto) só a volta principal roda.
- **Medido** (registro por volta, `KONGO_RAM_WATCH`): giro 30 = −11264 em 128 voltas; 60 = −11264 em 255 voltas.
  Andar 26,2 vs 13,2 unidades/volta. 58 imagens novas/s girando ou andando; detector de tremedeira 0.
- **Lua do HUD e outras animações paradas:** os contadores (`0x8010D60A`, `0x80110E94`) andam na interrupção de VBlank
  (60/s nos dois modos), não no passo: já ficam certos a 60 (53 imagens novas/s parado).

## Menus e mapa automático (feito, 2026-12-07)

- **Portão por lista de tarefas verificadas** (`k_converted_tasks` em `kongo_fps.c`): a volta só vira passo completo
  quando a tarefa de campo existe (`0x80028714` andando, `0x80028904` com menu/mapa por cima) **e** todas as tarefas
  ativas estão na lista das cenas medidas: vista 3D, barra de comandos, submenu COMP, mapa automático. Qualquer outra
  tarefa (diálogo, evento, batalha, outros menus como STATUS) mantém o comportamento original (30, velocidade certa)
  até ser medida e incluída.
- **Repetição de tecla** (`0x80018D44`, estado em `0x800B97F8`, 12 bytes por porta: +0 anterior, +2 segurado,
  +4 apertado com repetição, +6 recém-apertado, +8 contador, +9 atraso): conta passos. Na volta intermediária o
  controle é lido (toque novo vale na hora), mas tecla segurada não avança o contador nem repete. Medido: mesmos
  instantes de repetição a 30 e a 60.
- **Lua do HUD** (`0x80022AD8`, tarefa `800228D8`): par de contadores 8×8 que avança por passo e **devolve o quadro
  atual** (`*a0`), usado para escolher o sprite. Na volta intermediária não avança, mas devolve o quadro (sem isso a
  lua piscava — achado pelo usuário e pelo detector de tremedeira). Troca de quadro a cada 0,267 s nos dois modos.
- **Barra azul giratória** (`0x80023C58`, argumento 5 = ponteiro do ângulo, −64 por passo, volta para 0x1000): meio
  giro por volta. Período 2,1 s nos dois modos.
- **Seta do jogador no mapa** (tarefa `0x8003BCA0`): contador `*($gp+0x7E0)+0x161E` por passo, alterna o sprite
  `$gp+0x7DC` a cada 10 passos. Na volta intermediária contador e sprite são devolvidos. Piscada 0,333 s nos dois modos.
- **Som**: o driver escreve por VBlank (`0x8007CCF4`), não por passo: música e efeitos já ficam certos.
- **Medido a 60:** girando 55–58, andando 58, barra 58, mapa 58 imagens novas/s; STATUS (fora da lista) 30;
  tremedeira 0 na vista 3D, mapa e COMP.

## Demais menus (feito, 2026-12-07)

Primeira tela de MAGIC, ITEM, EQUIP, STATUS, CHANGE e dos itens do COMP (Summon, Return, Remove, Recover) medida
30 × 60 (`ram_speed.py`, deriva e pulsos) e incluída na lista. Tarefas novas: janela de mensagem `8002103C` (o ▼ não
anima), MAGIC `8011F720`, ITEM `8011D8E8`, EQUIP `8004340C`/`8011B9AC`/`8011CF54`, STATUS `8006C570`, CHANGE
`8006808C`/`8006D800`.

- **Cursor do CHANGE** (`0x800682E8`, a0 = tarefa, `*(tarefa+0x34)+0x7C` = contador do pulso de cor 0..14 por
  passo): na volta intermediária o contador é devolvido.
- **Medido a 60:** 50–58 imagens novas/s em todos (30 no modo 30); tremedeira 0; CHANGE sem diferença de velocidade.
- **Fora da lista ainda** (ficam no original): as subtelas (alvo de item, escolha de equipamento, listas de demônios
  com o grupo cheio etc.), diálogos/eventos, batalha, cidade.

## Mapa da cidade (investigado, 2026-12-07)

Savestate `build/states/citymap.pst` (Kichijoji, rua vertical; carregar copiando para o slot 11 — só há 12 slots,
0..11 — e devolver `recover.pst` depois). Tarefas ativas: `80015714` (mapa), `80044494`, `800228D8` (lua),
`80023950`, `80023488`, `800246B0`, `80024040`, raiz. Não há a tarefa de campo `0x80028714`: o portão atual não liga.

- Estrutura `S = *($gp+0x754) + 0x84DC` (`*($gp+0x754)` = `0x80172FA0` no savestate): `+0/+2` casa x/y,
  `+6/+8` deslocamento por passo (direção × velocidade; `0x8009E80C` tabela de direções), `+0xA` contador do passo
  (−1 parado), `+0x11` velocidade (1 andando, 2 correndo).
- `0x80016204` começa o passo (contador 7, ou 3 correndo); `0x80016618` é o passo: contador −1; ao chegar a 0 fecha a
  casa (contagem de passos `*($gp+0x754)+0x2C` para a lua, encontro aleatório `0x8004F28C`/`0x8004C06C`, coordenadas).
  8 passos por casa a 30.
- Desenho `0x80015BFC`: deslocamento da rolagem = `+6/+8 × (cheio − contador)`, cheio = 8 (4 correndo), em
  unidades inteiras (±1 por passo andando): **não existe meia unidade** para um quadro intermediário. Rolagem lisa a
  60 exigiria mudar a conta do desenho (gancho em `0x80016AF0`, chamado logo após, mexendo no quadro da pilha do
  chamador `sp+0x20/0x22/0x28/0x2A`) e só funciona se a unidade valer 2 px — não verificado.
- Converter só a velocidade (passo e início só na volta principal) é simples, mas a rolagem continuaria mudando
  30×/s: sem ganho visual. Decisão pendente com o usuário.

## Ferramentas

- `KONGO_RAM_DUMP=<arquivo>` / `KONGO_RAM_SEQ=<dir>;<primeira volta>;<quantas>` /
  `KONGO_RAM_WATCH=<arquivo>,<endereço>,<bytes>` (registro por volta; em `port/Kongo/src/kongo_fps.c`).
- Quem escreve num endereço: `PSX_DEBUG_SERVER=1` liga o servidor TCP (porta 4370; uma requisição JSON por conexão);
  `wtrace_arm` `{lo,hi}` e depois `wtrace_dump` dão PC, `$ra` e quadro de cada escrita.
- `tools/dev/ram_tasks.py` lista as tarefas; `tools/dev/ram_diff.py` acha valores que se movem por passo;
  `tools/dev/ram_speed.py <seq@30> <seq@60> [--osc]` compara a velocidade (ou as inversões, para pulsos) de cada
  valor entre os dois modos. `KONGO_FPS60_SCENE=all` liga o portão em qualquer cena (só para medir).
- `tools/dev/frame_rate.ps1 -Trace x.csv` grava o brilho médio da região por amostra (comparar períodos de animação);
  passos `kKEY*n`.
- Teclado: ○ = `X` (confirma/abre menu), ✕ = `S` (volta), ↑↓←→ setas.
- Savestates de teste (derivados do disco, fora do Git), em `port/Kongo/saves/openbios/state_80013FDC_slotNN.pst` e
  cópia em `build/states/`: slot 0 = vista 3D (`view3d.pst`), 1 = mapa automático (`automap.pst`), 2 = submenu COMP
  (`comp_menu.pst`), 3 MAGIC, 4 ITEM, 5 EQUIP, 6 STATUS, 7 CHANGE, 8 Summon, 9 Return, 10 Remove, 11 Recover
  (`<nome>.pst`). Carregar com `PSX_LOAD_SLOT=N` (~8 s). Os testes de tela usam janela 1280 (`settings.toml`
  `fullscreen = 0`, `window_width = 1280`); depois voltar para tela cheia 1920.
