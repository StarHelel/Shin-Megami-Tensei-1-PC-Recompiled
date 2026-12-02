# Tarefas — Kongo (SMT1 PS1 → PC)

Requisitos fixos do usuário: ver memória do projeto / primeira conversa (2026-12-02). Status: `feito`, `em andamento`, `pendente`.

| Id | Tarefa | Pronto quando… | Status |
|---|---|---|---|
| T001 | Pesquisa de ports/recomps de PS1 | `docs/RESEARCH.md` escrito | feito |
| T002 | Patch inglês automático (`tools/disc/xdelta.py`) | patch v1.1 aplicado a uma cópia, SHA-1 confere | feito |
| T003 | Leitor ISO9660 (`tools/disc/iso9660.py`) | lista e extrai arquivos do disco | feito |
| T004 | Testes sem dados do jogo (VCDIFF sintético, package guard) | `tests/run_all.py` passa | feito (7 testes; falta ISO sintética) |
| T010 | Projeto de jogo PSXRecomp (`port/Kongo`: `game.toml`, seeds, `symbols.toml`) a partir do disco **traduzido** | `generate` produz o C | feito (3777 funções, 179 shards; patch `[KONGO]` em `tools/upstream/patch_test_registration.py`) |
| T011 | Primeiro build e boot até a tela título | tela título em inglês vista | em andamento: build ok (`port/Kongo/build-release/Kongo.exe`), abertura com legenda inglesa vista em 2026-12-02 (`tools/dev/boot_shot.ps1`); tela título ainda não vista |
| T012 | Captura e compilação estática dos overlays | jogo inteiro sem interpretador nas áreas testadas | pendente |
| T020 | Resolução interna selecionável (1x…8x / 720p…4K) | troca no launcher reflete no jogo | pendente |
| T021 | 30/60 FPS. O PSXRecomp só gera quadros intermediários com um "scene provider" por jogo (docs/FRAME_GENERATION.md); alternativa: achar o VSync(n) do laço principal e dobrar a taxa compensando os contadores de tempo | 60 FPS sem acelerar a lógica, detector de tremedeira = 0 | pendente |
| T030 | Controles Xbox / PS4 / PS5 / Switch (SDL3) | todos reconhecidos, layout correto | pendente |
| T031 | Ícones de botão por controle gerados das texturas do jogo (glifos ○×△□ da fonte do jogo, recoloridos/recombinados) | prompts mudam conforme o controle | pendente |
| T040 | Dump de todas as texturas (VRAM → PNG, hash formato DuckStation) | dump completo de uma sessão de jogo | pendente |
| T041 | Upscaling IA para 4K (Real-ESRGAN ncnn Vulkan, baixado pelo instalador) | pacote gerado no PC do usuário e carregado pelo runtime | pendente |
| T050 | DLSS (Streamline, preset K forçado) DLAA/Quality só em RTX. Texturas HD só aparecem no renderizador OpenGL; DLSS precisa de D3D/Vulkan: interop GL→Vulkan (GL_EXT_memory_object) no present | opção só aparece em GPU suportada; imagem verificada | pendente |
| T060 | Launcher (SDL3 + ImGui, igual ao do Monado), PT-BR/EN/ES | `Kongo.exe` abre e lança o jogo | em andamento (abre, detecta GPU/dependências; falta lançar o jogo) |
| T061 | Instalador dentro do launcher (`tools/install_run.ps1`): detecta e baixa dependências (Python, Git, toolchain, PSXRecomp, Real-ESRGAN, Streamline/DLSS) | instalação do zero em PC limpo | em andamento (script escrito, não verificado) |
| T062 | `tools/package_guard.py` | recusa pacote com arquivo derivado | feito |
