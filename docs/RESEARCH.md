# Pesquisa — recompilação de PS1 e ports existentes de SMT1

Data: 2026-12-02.

## Já existe port de PC de SMT1 (PS1)?

Não. O que existe:

| Projeto | Estado | Uso para nós |
|---|---|---|
| [smt-decomp](https://github.com/thecommandochicken/smt-decomp) (movido para Codeberg: `Chickenzes/smt-decomp`) | decompilação "very WIP"; repositório do GitHub arquivado em 2025-08-23; objetivo declarado era um port de PC de SMT1/SMT2/if... | nomes de funções e estruturas (referência de engenharia reversa, sem copiar código) |
| [Shin-Megami-Tensei-Recompilation-Collection-](https://github.com/DainDais/Shin-Megami-Tensei-Recompilation-Collection-) | 2 commits, só uma pasta "SMT if/patched"; nada executável | nenhum |
| Versões oficiais (SFC, PCE, Mega-CD, GBA, iOS/Android 2014) | não são o jogo de PS1 | nenhum |

## Recompiladores estáticos de PS1

| Projeto | Licença | Maturidade | Observações |
|---|---|---|---|
| **[PSXRecomp](https://github.com/RetroPortingToolKit/psxrecomp)** (mstan / RetroPortingToolkit) | PolyForm Noncommercial 1.0.0 + PERMISSIONS.md | beta, 440★, 15+ ports publicados (Mega Man X4–X6, Tomba 1/2, Ape Escape, Xenogears, GT2…) | MIPS→C, runtime LLE com OpenBIOS embutido, fallback de interpretador + cache de overlays, renderizadores OpenGL/Vulkan com resolução interna alta, PGXP, widescreen, **pacotes de texturas HD no formato DuckStation** (`docs/HD_TEXTURE_PACKS.md`), apresentação de framerate (`docs/FRAME_RATE.md`), toolchain própria (clang/CMake/Ninja) baixada por `psxrecomp_cli.py ensure-toolchain`, launcher `recomp-ui` |
| [Azure-Dreams-HD-Recompilation](https://github.com/PotionDweller/Azure-Dreams-HD-Recompilation) | — | port completo sobre PSXRecomp | modelo de projeto de jogo: `game.toml`, mods em C, presets, empacotamento sem dados do jogo, overlays capturados e compilados pelo próprio jogador |
| [PS1Recomp](https://github.com/PS1Recomp/ps1-recomp) | GPLv3 | 31★, demonstra Crash Bandicoot | BIOS e PsyQ em HLE, rasterizador por software + saída OpenGL; menos maduro |
| [RecompOne](https://github.com/BlackLabelHQ/RecompOne) | — | — | gera C#; não serve ao nosso pipeline C/C++ + DLSS |

**Escolha: PSXRecomp** — é o único com vários jogos completos, renderizador por GPU com resolução interna configurável
(pré-requisito do DLSS), pacotes de texturas substitutas (pré-requisito do upscaling 4K) e captura de overlays
(SMT1 carrega código por overlays; o patch inglês 1.1 reescreveu esse carregador sem automodificação, o que ajuda).
Consequência: o projeto é gratuito e não comercial (Constituição art. III.1).

## Fatos do disco (verificados)

- Um único track MODE2/2352, 132 443 472 bytes, SHA-1 `74e08833…` (Redump: `Shin Megami Tensei (Japan) [SLPS-03170].bin`;
  o `.cue` do usuário cita esse nome, diferente do arquivo real — o instalador gera seu próprio `.cue`).
- Executável `SLPS_031.70`: carga 0x80010000, entrada 0x80013FDC, texto 0xA7800.
- Sistema de arquivos ISO só lista `SYSTEM.CNF`, o executável, `DUMMY.DAT` e 6 vídeos `.STR`; o resto dos dados é
  lido por LBA direto (fora do ISO9660).
- Patch inglês v1.1 (`.xdelta`, VCDIFF com compressão secundária LZMA): aplicado por `tools/disc/xdelta.py`
  (decodificador próprio, só biblioteca padrão); todas as somas Adler-32 das janelas conferem; resultado SHA-1 `0935ad3a…`.

## Pendências de pesquisa

- Ler `docs/FRAME_RATE.md`, `HD_TEXTURE_PACKS.md`, `HOST_GPU_DRAW.md` do PSXRecomp para planejar 60 FPS, texturas 4K e o
  ponto de integração do DLSS (o renderizador precisa expor cor/profundidade/vetores de movimento; jogo é majoritariamente
  2D em primeira pessoa, então DLSS atua basicamente como upscaler espacial com jitter).
