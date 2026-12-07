# Alterações no PSXRecomp (Constituição art. IV.2)

PSXRecomp fixado em `c6d850a17e7e6365840cdf50a30df12861cb8d24` (`tools/deps.json`). Cada alteração é aplicada pelo
instalador por um script idempotente em `tools/upstream/` e marcada `[KONGO]`.

| Tarefa | Arquivo | Script | Por quê | Vale enviar upstream? |
|---|---|---|---|---|
| T010 | `runtime/check_test_registration.cmake` | `patch_test_registration.py` | dois testes Python (`test_audited_region_cache.py`, `test_debug_transport.py`) não estão registrados e a própria checagem do framework impede o `cmake` de configurar | sim (registrar os testes) |
| T011 | — (só flag de compilação) | `install_run.ps1`: `CXXFLAGS=-DFMT_CONSTEVAL=` | o fmt 9.1.1 embutido rejeita suas próprias strings de formato como `consteval` no clang 22 da toolchain | sim (atualizar o fmt ou definir a macro no CMake) |
| T041 | `runtime/src/duckstation_texture_pack.cpp`, `runtime/src/gpu_hd_textures.cpp` | `patch_hd_texture_budget.py` | o pacote HD do Kongo é 9× (4K = 2160 ÷ 240 linhas): uma página 256×256 vira 2304×2304 RGBA (21 MiB), e o cache de imagens decodificadas e o de composições (64 MiB cada) só comportam 3; os dois sobem para 1 GiB | sim (orçamento configurável ou proporcional à escala do pacote) |
| T050 | `runtime/src/gpu_gl_renderer.c`, `runtime/src/gpu.c` | `patch_d3d12_present.py` | a troca de quadro do OpenGL (`gl_window_swap`) ganha um desvio (`psx_present_override`) para o Kongo apresentar em DirectX 12 com DLAA e DLSS Frame Generation (`port/Kongo/src/kongo_d3d12.cpp`); nulo por padrão, e se devolver 0 o OpenGL apresenta como antes. O `gpu.c` conta as trocas de buffer de exibição do jogo (`g_kongo_display_flips`, GP1(05h) com endereço novo): o runtime apresenta todo VBlank, e o Frame Generation precisa saber quais imagens são novas | talvez (gancho genérico de apresentação) |
