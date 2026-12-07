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

## Ferramentas

- `KONGO_RAM_DUMP=<arquivo>` / `KONGO_RAM_SEQ=<dir>;<primeira volta>;<quantas>` /
  `KONGO_RAM_WATCH=<arquivo>,<endereço>,<bytes>` (registro por volta; em `port/Kongo/src/kongo_fps.c`).
- Quem escreve num endereço: `PSX_DEBUG_SERVER=1` liga o servidor TCP (porta 4370; uma requisição JSON por conexão);
  `wtrace_arm` `{lo,hi}` e depois `wtrace_dump` dão PC, `$ra` e quadro de cada escrita.
- `tools/dev/ram_tasks.py` lista as tarefas; `tools/dev/ram_diff.py` acha valores que se movem por passo.
- Savestate de teste: `build/states/view3d.pst` copiado para `saves/openbios/state_80013FDC_slot00.pst` e carregado
  com `PSX_LOAD_SLOT=0` (abre direto na vista 3D em ~8 s; derivado do disco, fora do Git).
