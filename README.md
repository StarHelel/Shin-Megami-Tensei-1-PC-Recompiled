# Kongo — Shin Megami Tensei (PS1) nativo no PC

Port de PC do *Shin Megami Tensei* de PlayStation (Japão, SLPS-03170) por **recompilação estática**: o código MIPS do
jogo vira C e é compilado como programa nativo do Windows sobre o [PSXRecomp](https://github.com/RetroPortingToolKit/psxrecomp).
O texto é trocado para **inglês** automaticamente na instalação (tradução de fãs v1.1 de Tom, Fothsid e FlashPV).

Projeto de fãs **gratuito**, sem relação com Atlus, SEGA ou Sony. **Não inclui nenhum arquivo do jogo**: você usa o
seu próprio disco.

## Créditos

- Tradução inglesa (v1.1): Tom, Fothsid e FlashPV.
- Remix da música de batalha (combates comuns): **Tonica ★GF★** —
  ["Shin Megami Tensei I - Battle Theme [Remix]"](https://youtu.be/rZcbfJxa5Us). No launcher (aba Áudio → Música de
  batalha) dá para voltar à música original.
- Base: [PSXRecomp](https://github.com/RetroPortingToolKit/psxrecomp) (PolyForm Noncommercial).

## Como instalar

1. Tenha o `.cue`/`.bin` do seu disco e o patch `ShinMegamiTenseiPS1_English_v1.1.xdelta` na mesma pasta (ou numa
   pasta `translation` ao lado do disco).
2. Abra **`SMT1.exe`** → aba **Instalação** → **Escolher...** → selecione o `.cue` ou `.bin`.
3. Clique em **Instalar**. O instalador confere o disco e baixa sozinho o que faltar (Python, Git, PSXRecomp, toolchain,
   upscaler de IA e, em placas NVIDIA RTX, o DLSS), aplica a tradução numa **cópia** do disco e recompila o jogo.
4. Clique em **JOGAR**.

## Estado (veja `docs/dev/tasks.md`)

| Recurso | Estado |
|---|---|
| Tradução inglesa automática | feito (verificado por SHA-1) |
| Launcher + instalador (`SMT1.exe`) | feito, falta testar instalação em PC limpo |
| Jogo recompilado | compila e roda a abertura em inglês; jogo completo não verificado |
| Resolução interna, 30/60 FPS, controles Xbox/PS4/PS5/Switch, texturas 4K por IA, DLSS (preset K, DLAA/Qualidade) | pendente — **não verificado** |

## Para desenvolvedores

Regras do projeto: [CONTRIBUTING.md](CONTRIBUTING.md). Pesquisa: [docs/RESEARCH.md](docs/RESEARCH.md).
Launcher: `bash tools/launcher/build.sh` (MSYS2 UCRT64 em `C:\msys64`). Testes: `python -I tests/test_xdelta.py`.
