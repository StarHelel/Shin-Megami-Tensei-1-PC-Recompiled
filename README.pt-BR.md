# Kongo — Shin Megami Tensei (PS1) nativo no PC

*Read in English: [README.md](README.md)*

Port de PC do *Shin Megami Tensei* de PlayStation (Japão, SLPS-03170) por **recompilação estática**: o código MIPS do
jogo vira C e é compilado como programa nativo do Windows sobre o [PSXRecomp](https://github.com/RetroPortingToolKit/psxrecomp).
O texto é trocado para **inglês** automaticamente na instalação (tradução de fãs v1.1 de Tom, Fothsid e FlashPV).

**O jogo inteiro é jogável**: ele já foi zerado do começo ao fim no port.

Projeto de fãs **gratuito**, sem relação com Atlus, SEGA ou Sony. **Não inclui nenhum arquivo do jogo**: você usa o
seu próprio disco. O jogo é recompilado **no seu PC** durante a instalação.

## Créditos

- *Shin Megami Tensei* © ATLUS. A arte da capa usada no ícone do launcher (`tools/launcher/cover.jpg`,
  `smt1_icon.png`, `smt1.ico`) pertence à **Atlus**; está aqui só para identificar o jogo, sem fins comerciais.
- Tradução inglesa (v1.1): Tom, Fothsid e FlashPV.
- Remix da música de batalha (combates comuns): **Tonica ★GF★** —
  ["Shin Megami Tensei I - Battle Theme [Remix]"](https://youtu.be/rZcbfJxa5Us). No launcher (aba Áudio → Música de
  batalha) dá para voltar à música original.
- Base: [PSXRecomp](https://github.com/RetroPortingToolKit/psxrecomp) (PolyForm Noncommercial).
- AMD FSR 4.1.2 e FSR 3.1 (FidelityFX SDK 2.4.0) e NVIDIA DLSS (Streamline): baixados dos sites oficiais durante a instalação.
- Pacote de texturas 4K: demônios e personagens vêm da arte oficial (© **Atlus**; imagens da
  [Megami Tensei Wiki](https://megatenwiki.com)), com edição por IA no segundo quadro da animação (Qwen-Image). As
  demais texturas são ampliações por IA feitas com [Real-ESRGAN](https://github.com/xinntao/Real-ESRGAN),
  [4x-Rebout](https://openmodeldb.info/models/4x-Rebout) de LyonHrt (CC BY-NC-SA 4.0) e
  [4x-SGI](https://openmodeldb.info/models/4x-SGI) (GPL-3.0). Só para uso não comercial.

## Requisitos

- Windows 10 ou 11, 64 bits.
- Placa de vídeo com **DirectX 12** (qualquer placa NVIDIA, AMD ou Intel dos últimos anos, com o driver atualizado).
- Uns **10 GB livres** no disco onde fica esta pasta (uns **4 GB** sem as texturas 4K), e internet durante a instalação
  (só o pacote de texturas 4K tem 2 GB).
- O `.cue`/`.bin` do **seu** disco japonês (SLPS-03170) e o patch `ShinMegamiTenseiPS1_English_v1.1.xdelta`.

Python 3.11+, Git, PSXRecomp, a toolchain (clang, CMake, Ninja), o FFmpeg, o AMD FSR e, em placas
NVIDIA RTX, o DLSS: **o instalador confere e baixa sozinho** o que faltar. A aba **Instalação** do launcher mostra, antes
de começar, o que o PC já tem e o que falta. Se ela apontar falta de DirectX 12 ou espaço, resolva isso antes
(atualize o driver da placa de vídeo / libere espaço).

## Como instalar

1. Baixe o `SMT1_pc.zip` em [Releases](https://github.com/StarHelel/Shin-Megami-Tensei-1-PC-Recompiled/releases) e extraia numa pasta **sem acentos e com caminho curto** (ex.: `C:\Jogos\SMT1`).
2. Ponha o `.cue`/`.bin` e o patch `.xdelta` na mesma pasta (ou o patch numa pasta `translation` ao lado do disco).
3. Abra **`SMT1.exe`** → aba **Instalação** → **Escolher...** → selecione o `.cue` ou `.bin`.
4. Clique em **Instalar**. O instalador confere o disco (SHA-1) antes de baixar qualquer coisa, aplica a tradução
   numa **cópia** do disco (o seu arquivo não é alterado), recompila o jogo e, no final, baixa o pacote de
   texturas 4K do Google Drive (2 GB, conferido por SHA-256). O registro completo fica em `build\install.log`.
   Para instalar só o jogo, com as texturas originais, desmarque **Baixar as texturas em 4K** antes de clicar em
   Instalar. Dá para baixá-las depois: marque e clique em **Reparar / atualizar**.
   Se o download do pacote falhar (o Google Drive limita downloads por dia), o jogo já está instalado e funciona:
   clique em **Reparar / atualizar** mais tarde e o download continua de onde parou.
5. Clique em **JOGAR**.

Se algo falhar, a instalação para com a explicação; rodar de novo continua de onde parou (o que já está pronto é pulado).

## Música de batalha remixada (opcional)

Nos combates comuns o Kongo pode tocar o remix **"Shin Megami Tensei I - Battle Theme [Remix]" de Tonica ★GF★** no
lugar da música original. O remix é obra do Tonica ★GF★ e **não vem com o Kongo**: sem ele, o jogo toca a música
original normalmente.

Se você tem a música:

1. Use a faixa completa do vídeo do Tonica ★GF★: <https://youtu.be/rZcbfJxa5Us> (3 min 13 s, sem cortes).
2. Renomeie o arquivo para `battle_remix` mantendo a extensão (`.mp3`, `.m4a`, `.webm`, `.opus`, `.ogg`, `.flac` ou
   `.wav`) e ponha numa pasta `music` dentro da pasta do Kongo, ao lado do `SMT1.exe`:
   ```
   SMT1_pc\
     SMT1.exe
     music\
       battle_remix.mp3
   ```
3. **Ainda não instalou?** É só instalar: o instalador converte a música sozinho.
   **Já instalou?** Abra o PowerShell na pasta do Kongo (Shift + botão direito numa área vazia da pasta →
   *Abrir janela do PowerShell aqui*) e rode:
   ```powershell
   python -I tools\music\make_music.py
   ```
   Deve aparecer `ok: ...battle_remix.kbgm (193.4 s, ...)`. (Clicar em **Instalar** de novo também funciona, só que
   demora mais.)
4. No launcher, aba **Áudio** → **Música de batalha** → **Remix**. A linha "Remix da música de batalha" da aba
   Instalação passa a mostrar **ok**.

Os pontos de loop são tempos dentro da faixa, então qualquer cópia fiel serve. Se aparecer
`AVISO: ... Não parece ser a mesma faixa`, o arquivo tem outra duração (cortado, outra versão, com introdução
extra): o jogo continua com a música original.

## Gráficos (aba Gráficos do launcher)

| API | O que é |
|---|---|
| OpenGL | o renderizador OpenGL do PSXRecomp |
| OpenGL + DirectX 12 (padrão) | imagem feita em OpenGL e apresentada em DirectX 12: **DLSS** (DLAA + Frame Generation 2x) em placas RTX; nas outras, **AMD FSR 4.1.2** com AA nativo + **FSR 3.1 Frame Generation** 2x. Em placas que não são AMD, o FSR 4 usa o modelo INT8 (não oficial, como o OptiScaler) ou o INT8 Lite, mais leve |
| **DirectX 12 nativo** | renderizador DirectX 12 próprio do Kongo com **AMD FSR 3.1.6** em qualquer placa: AA nativo (melhor imagem) ou Quality (mais leve), + **FSR Frame Generation 3.1.6** 2x |

Também: resolução interna (até 4K), 30/60 FPS, texturas 4K, controles Xbox / PlayStation / Switch.

## Cheats (aba Cheats do launcher)

Todos vêm desligados. Valem a partir da próxima vez que o jogo for aberto.

| Cheat | O que faz |
|---|---|
| Travar alinhamento | Os pontos de alinhamento ganhos não mudam o alinhamento atual (Law / Neutral / Chaos) |
| Dinheiro 999.999 | O dinheiro vira 999.999 ao começar ou carregar um jogo; gastar funciona normalmente |
| Magnetita 9.999 (travada) | A magnetita fica sempre em 9.999 |
| 5 pontos de atributo por nível | Cada nível do personagem principal dá 5 pontos para distribuir, em vez de 1 |
| Drops de inimigos garantidos | Todo inimigo que tem um item sempre o deixa ao morrer |
| Fiends garantidos | Os inimigos fixos que podem virar um fiend (David, Pale Rider ou Daisoujou) sempre viram, em vez de 1 vez em 256 |
| XP ganho em batalhas | Multiplica o XP: 3x, 5x, 10x, 16x, 99x, 255x ou 9999x (a EXP continua parando em 9.999.999) |

## Calculadora de fusão

`SMT1FusionCalculator.exe` (Windows) e `SMT1FusionCalculator.apk` (Android 8.0 ou mais novo, interface para toque)
mostram todas as fusões de demônios, inclusive as receitas de três demônios, com as regras tiradas do código do
próprio jogo. Elas são geradas a partir do seu disco, por isso não vêm no download: veja
[tools/fusion/README.md](tools/fusion/README.md) (em inglês).

## O que testar e relatar

- Se a instalação terminou (se não, mande o `build\install.log`).
- Se o jogo roda bem nas três opções de API, principalmente **DirectX 12 nativo** com FSR AA nativo e Quality.
- Áudio engasgando, tremores na imagem, quedas de FPS, travamentos (com o ponto do jogo e a placa de vídeo usada).

## Limitações conhecidas

- Ainda não há pacote de vídeos (FMVs) em 4K: as cenas de vídeo rodam na resolução original. Quando ficar pronto, o
  instalador vai baixá-lo como faz com as texturas.
- Cerca de 36 demônios ainda têm o visual antigo, ampliado por IA, em vez da arte oficial.

## Para desenvolvedores

Regras do projeto: [CONTRIBUTING.md](CONTRIBUTING.md). Pesquisa: [docs/RESEARCH.md](docs/RESEARCH.md). Tarefas:
[docs/dev/tasks.md](docs/dev/tasks.md). Mudanças no PSXRecomp: [docs/UPSTREAM.md](docs/UPSTREAM.md).
Launcher: `bash tools/launcher/build.sh` (MSYS2 UCRT64 em `C:\msys64`). Testes: `python -I tests/run_all.py`.
Os pacotes HD que o instalador baixa estão em `tools/deps.json` (`packs`); as ferramentas de IA que os criam, em
`tools/deps_dev.json`.
