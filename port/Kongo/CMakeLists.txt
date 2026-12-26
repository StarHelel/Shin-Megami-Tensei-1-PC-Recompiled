cmake_minimum_required(VERSION 3.20)
set(PSXRECOMP_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/psxrecomp" CACHE PATH
    "Path to psxrecomp")
if(NOT EXISTS "${PSXRECOMP_ROOT}/runtime/runtime.cmake")
    message(FATAL_ERROR
        "PSXRecomp runtime is missing: ${PSXRECOMP_ROOT}/runtime/runtime.cmake\n"
        "This project expects the psxrecomp framework checkout at ${PSXRECOMP_ROOT}.\n"
        "Run: git submodule update --init --recursive\n"
        "If psxrecomp/ is not a submodule, set -DPSXRECOMP_ROOT=<path-to-psxrecomp>.")
endif()

project(Kongo LANGUAGES C CXX)

# --- Opt-in product surfaces (OFF by default in the framework) -------------
# Scaffold prompts / flags fill these. Without recomp-ui, PSX_RECOMP_UI is OFF.
# The wizard (WIZARD_CMAKE_BLOCK / ENABLE_SETUP_WIZARD) is the first-run disc
# picker; releases are compiled from the committed generated/ C, so it never
# needs to generate or rebuild anything on a player's machine.
set(PSX_RECOMP_UI OFF CACHE BOOL
    "No recomp-ui submodule in this scaffold" FORCE)
# Full netplay UI -- enable after adding recomp-ui + testing:
# if(EXISTS "${PSXRECOMP_ROOT}/lib/recomp-net/CMakeLists.txt")
#     set(PSX_NETPLAY ON CACHE BOOL "..." FORCE)
# endif()
# First-run setup wizard -- enable after testing:
# set(PSX_SETUP_WIZARD ON CACHE BOOL "..." FORCE)
# [KONGO] The game renders with OpenGL (HD textures are OpenGL-only). The framework's Vulkan backend would pick up
# MSYS2's headers, which break the toolchain's libc++; DLSS uses its own GL->Vulkan bridge (T050).
set(PSX_ENABLE_VULKAN OFF CACHE BOOL "Kongo: no framework Vulkan renderer" FORCE)
include("${PSXRECOMP_ROOT}/runtime/runtime.cmake")

# This project's own mod catalog. The FRAMEWORK stages it -- together with its
# builtin psx.* packages -- into <exe-dir>/mods/bundled, and refuses to
# configure if a catalog exists here but is not declared. Shared Internal
# Resolution is included even with a builtin allowlist, enabled at 4x on fresh
# profiles, with 1x..32x choices; do not supply a title-local copy of that id.
# Never copy the catalog by hand: five titles did, and framework 4cc04be3's rename of the staged
# directory broke all five silently (bead beads-eio.3.101).
set(PSX_PRELOADED_MODS "${CMAKE_CURRENT_SOURCE_DIR}/mods/preloaded")
if(NOT IS_DIRECTORY "${PSX_PRELOADED_MODS}")
    set(PSX_PRELOADED_MODS "NONE")
endif()

psxrecomp_add_game_runtime(psx-runtime
    PRELOADED_MODS_DIR "${PSX_PRELOADED_MODS}"
    # ENABLE_NETPLAY_IF_PRESENT
    # NETPLAY_LOBBY_URL ws://netplay.retcomm.net:8765
    # ENABLE_SETUP_WIZARD
    WINDOW_TITLE "Kongo"
    DEFAULT_GAME_CONFIG_PATH "game.toml"
    MAX_PLAYERS 1
    # LAUNCHER_BOXART "${CMAKE_CURRENT_SOURCE_DIR}/launcher_assets/img/boxart.tga"
    APP_ICON "${CMAKE_CURRENT_SOURCE_DIR}/assets/psxrecomp.ico"
    # Committed game C (psxrecomp_cli.py generate; git add generated). Release
    # CI configures with -DPSXRECOMP_REQUIRE_GAME_C=ON so a checkout without
    # it fails instead of building a setup host.
    GEN_MARKER "generated/SLPS_031.70_dispatch.c"
    GEN_FULL_GLOB "generated/SLPS_031.70_full_*.c"
    # [KONGO] title code: 60 FPS hooks (T021); DirectX 12 presentation with DLAA + DLSS Frame Generation (T050),
    # or AMD FSR 4 native AA + FSR Frame Generation (T072); cheats from the launcher (T073)
    EXTRAS_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/src/kongo_fps.c"
                   "${CMAKE_CURRENT_SOURCE_DIR}/src/kongo_battle_ui.c"
                   "${CMAKE_CURRENT_SOURCE_DIR}/src/kongo_bgm.c"
                   "${CMAKE_CURRENT_SOURCE_DIR}/src/kongo_cheats.c"
                   "${CMAKE_CURRENT_SOURCE_DIR}/src/kongo_loading.c"
                   "${CMAKE_CURRENT_SOURCE_DIR}/src/kongo_d3d12.cpp"
                   "${CMAKE_CURRENT_SOURCE_DIR}/src/kongo_fsr.cpp"
    # CODEGEN_SETUP_SOURCES -- add with recomp-ui / wizard later
)

# [KONGO] T050: Streamline SDK headers, kept in external/streamline (MIT). The DLLs are loaded at run time from the
# exe's folder; the installer copies them from the SDK's bin/x64 (dev builds: from KONGO_STREAMLINE_DIR, below).
# D3D12 / DXGI / OpenGL import libraries come with the toolchain.
set(KONGO_STREAMLINE_DIR "C:/DLSS" CACHE PATH "NVIDIA Streamline SDK (bin/x64 DLLs for dev builds)")
target_include_directories(psx-runtime PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/external/streamline/include")
target_link_libraries(psx-runtime PRIVATE d3d12 dxgi opengl32)
set(_KONGO_SL_DLLS sl.interposer.dll sl.common.dll sl.dlss.dll sl.dlss_g.dll sl.reflex.dll sl.pcl.dll
    nvngx_dlss.dll nvngx_dlssg.dll)
foreach(_dll IN LISTS _KONGO_SL_DLLS)
    if(EXISTS "${KONGO_STREAMLINE_DIR}/bin/x64/${_dll}")
        add_custom_command(TARGET psx-runtime POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${KONGO_STREAMLINE_DIR}/bin/x64/${_dll}"
                "$<TARGET_FILE_DIR:psx-runtime>/${_dll}"
            VERBATIM)
    endif()
endforeach()

# [KONGO] T072: FidelityFX SDK 2.4.0 API headers, kept in external/fidelityfx (MIT). The signed DLLs are loaded at run
# time from the exe's folder; the installer copies them from the SDK's Kits/FidelityFX/signedbin (dev builds: from
# KONGO_FIDELITYFX_DIR, below).
set(KONGO_FIDELITYFX_DIR "C:/FidelityFX-SDK-2.4.0" CACHE PATH "AMD FidelityFX SDK (Kits/FidelityFX/signedbin DLLs for dev builds)")
target_include_directories(psx-runtime PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/external/fidelityfx/api/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/external/fidelityfx/upscalers/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/external/fidelityfx/framegeneration/include")
foreach(_dll amd_fidelityfx_loader_dx12.dll amd_fidelityfx_upscaler_dx12.dll amd_fidelityfx_framegeneration_dx12.dll)
    if(EXISTS "${KONGO_FIDELITYFX_DIR}/Kits/FidelityFX/signedbin/${_dll}")
        add_custom_command(TARGET psx-runtime POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${KONGO_FIDELITYFX_DIR}/Kits/FidelityFX/signedbin/${_dll}"
                "$<TARGET_FILE_DIR:psx-runtime>/${_dll}"
            VERBATIM)
    endif()
endforeach()

# [KONGO] T074: native Direct3D 12 renderer backend (renderer = "d3d12"), the base of the UWP / Xbox One X port. Its
# HLSL shaders become shader model 5.1 headers at build time, compiled by the d3dcompiler_47.dll that comes with Windows
# (hlsl2h.c): players do not have the Windows SDK and its fxc.exe.
set(_KONGO_D3D_DIR "${CMAKE_CURRENT_SOURCE_DIR}/src/d3d12")
set(_KONGO_D3D_GEN "${CMAKE_CURRENT_BINARY_DIR}/kongo_d3d12_gen")
if(MSVC) # the UWP build (uwp/build_uwp.cmd): it needs the Windows SDK anyway, and its linker only makes UWP programs
    file(GLOB _KONGO_SDK_BINS "C:/Program Files (x86)/Windows Kits/10/bin/10.*/x64")
    list(SORT _KONGO_SDK_BINS)
    list(REVERSE _KONGO_SDK_BINS)
    find_program(KONGO_FXC fxc PATHS ${_KONGO_SDK_BINS} REQUIRED)
else()
    add_executable(kongo-hlsl2h "${_KONGO_D3D_DIR}/hlsl2h.c")
    target_link_options(kongo-hlsl2h PRIVATE -static)
    # not beside the game: the launcher opens the first .exe of that folder
    set_target_properties(kongo-hlsl2h PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${_KONGO_D3D_GEN}")
endif()
set(_KONGO_D3D_HEADERS)
foreach(_entry geo:vs geo:ps tex:vs tex:ps blit:vs blit:ps pack:cs present:vs present:ps)
    string(REPLACE ":" ";" _parts "${_entry}")
    list(GET _parts 0 _prog)
    list(GET _parts 1 _stage)
    set(_out "${_KONGO_D3D_GEN}/kongo_d3d12_shaders/${_prog}_${_stage}.h")
    set(_hlsl "${_KONGO_D3D_DIR}/shaders/${_prog}.hlsl")
    if(MSVC)
        set(_compile "${KONGO_FXC}" /nologo /T ${_stage}_5_1 /E ${_stage}_main /O3 /Vn k_${_prog}_${_stage}
            /Fh "${_out}" "${_hlsl}")
    else()
        set(_compile kongo-hlsl2h "${_hlsl}" ${_stage}_main ${_stage}_5_1 k_${_prog}_${_stage} "${_out}")
    endif()
    add_custom_command(OUTPUT "${_out}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${_KONGO_D3D_GEN}/kongo_d3d12_shaders"
        COMMAND ${_compile}
        DEPENDS "${_hlsl}" $<$<NOT:$<BOOL:${MSVC}>>:kongo-hlsl2h>
        COMMENT "HLSL ${_prog} (${_stage})"
        VERBATIM)
    list(APPEND _KONGO_D3D_HEADERS "${_out}")
endforeach()
target_sources(psx-runtime PRIVATE "${_KONGO_D3D_DIR}/kongo_d3d12_renderer.cpp" ${_KONGO_D3D_HEADERS})
target_include_directories(psx-runtime PRIVATE "${_KONGO_D3D_GEN}" "${CMAKE_CURRENT_SOURCE_DIR}/psxrecomp/runtime/src")

# Stage runtime configs next to the exe for direct build/ launches. Only copy
# files that exist — never fail POST_BUILD when game_options.toml is absent.
foreach(_PSX_RUNTIME_CONFIG game.toml game_options.toml)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${_PSX_RUNTIME_CONFIG}")
        add_custom_command(TARGET psx-runtime POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_CURRENT_SOURCE_DIR}/${_PSX_RUNTIME_CONFIG}"
                "$<TARGET_FILE_DIR:psx-runtime>/${_PSX_RUNTIME_CONFIG}"
            COMMENT "Staging ${_PSX_RUNTIME_CONFIG}"
            VERBATIM)
    endif()
endforeach()
