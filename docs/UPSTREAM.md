# Alterações no PSXRecomp (Constituição art. IV.2)

PSXRecomp fixado em `c6d850a17e7e6365840cdf50a30df12861cb8d24` (`tools/deps.json`). Cada alteração é aplicada pelo
instalador por um script idempotente em `tools/upstream/` e marcada `[KONGO]`.

| Tarefa | Arquivo | Script | Por quê | Vale enviar upstream? |
|---|---|---|---|---|
| T010 | `runtime/check_test_registration.cmake` | `patch_test_registration.py` | dois testes Python (`test_audited_region_cache.py`, `test_debug_transport.py`) não estão registrados e a própria checagem do framework impede o `cmake` de configurar | sim (registrar os testes) |
| T011 | — (só flag de compilação) | `install_run.ps1`: `CXXFLAGS=-DFMT_CONSTEVAL=` | o fmt 9.1.1 embutido rejeita suas próprias strings de formato como `consteval` no clang 22 da toolchain | sim (atualizar o fmt ou definir a macro no CMake) |
