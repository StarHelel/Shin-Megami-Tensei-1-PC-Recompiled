// Kongo launcher: settings, controllers and the installer (SDL3 + Dear ImGui, SDL renderer), modelled on Monado's
// launcher (C:\claudeworks\xenoblade\tools\launcher). One static .exe: it needs nothing but Windows to run, so it can
// install everything else (Constitution art. I.3: every download comes from tools\deps.json, run by install_run.ps1).
// Strings are written in PT-BR and translated by T() (English, Spanish).
#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_sdlrenderer3.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dxgi.h>
#include <d3d12.h>
#include <shellapi.h>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <mutex>
#include <thread>
#include <atomic>

// ---------------------------------------------------------------- language
static int g_lang;  // 0 PT-BR, 1 English, 2 Español
static const char *const k_tr[][3] = {
    {"Gráficos", "Graphics", "Gráficos"},
    {"Controles", "Controls", "Controles"},
    {"Instalação", "Install", "Instalación"},
    {"Áudio", "Audio", "Audio"},
    {"Recompilação nativa para PC · configuração", "Native PC recompilation · settings", "Recompilación nativa para PC · configuración"},
    {"Idioma do launcher", "Launcher language", "Idioma del launcher"},
    {"Resolução interna", "Internal resolution", "Resolución interna"},
    {"Janela", "Window", "Ventana"},
    {"Tela cheia", "Fullscreen", "Pantalla completa"},
    {"Taxa de quadros", "Frame rate", "Tasa de fotogramas"},
    {"V-Sync", "V-Sync", "V-Sync"},
    {"DLSS (NVIDIA RTX)", "DLSS (NVIDIA RTX)", "DLSS (NVIDIA RTX)"},
    {"Desligado", "Off", "Desactivado"},
    {"DLAA (resolução nativa, melhor imagem)", "DLAA (native resolution, best image)", "DLAA (resolución nativa, mejor imagen)"},
    {"Preset K forçado.", "Preset K forced.", "Preset K forzado."},
    {"API gráfica", "Graphics API", "API gráfica"},
    {"DirectX 12 (necessário para DLSS)", "DirectX 12 (needed for DLSS)", "DirectX 12 (necesario para DLSS)"},
    {"DirectX 12 (necessário para DLSS e FSR)", "DirectX 12 (needed for DLSS and FSR)", "DirectX 12 (necesario para DLSS y FSR)"},
    {"OpenGL + DirectX 12 (DLSS / FSR 4)", "OpenGL + DirectX 12 (DLSS / FSR 4)", "OpenGL + DirectX 12 (DLSS / FSR 4)"},
    {"DirectX 12 nativo (FSR 3.1, base do Xbox)", "Native DirectX 12 (FSR 3.1, the Xbox base)", "DirectX 12 nativo (FSR 3.1, base de Xbox)"},
    {"AMD FSR 3.1 (AA nativo, melhor imagem)", "AMD FSR 3.1 (native AA, best image)", "AMD FSR 3.1 (AA nativo, mejor imagen)"},
    {"AMD FSR 3.1 Quality (renderiza menor e amplia, mais leve)", "AMD FSR 3.1 Quality (renders smaller and upscales, lighter)",
     "AMD FSR 3.1 Quality (renderiza más pequeño y amplía, más ligero)"},
    {"Renderizador DirectX 12 próprio do port (o mesmo do Xbox One X): FSR 3.1 e FSR Frame Generation 3.1. O Frame Generation liga sozinho quando o jogo está a 30 FPS.",
     "The port's own DirectX 12 renderer (the same as on Xbox One X): FSR 3.1 and FSR Frame Generation 3.1. Frame Generation turns itself on while the game runs at 30 FPS.",
     "Renderizador DirectX 12 propio del port (el mismo de Xbox One X): FSR 3.1 y FSR Frame Generation 3.1. El Frame Generation se activa solo cuando el juego va a 30 FPS."},
    {"Tecnologia de imagem", "Image technology", "Tecnología de imagen"},
    {"Anti-aliasing", "Anti-aliasing", "Antialiasing"},
    {"AMD FSR 4 (AA nativo, melhor imagem)", "AMD FSR 4 (native AA, best image)", "AMD FSR 4 (AA nativo, mejor imagen)"},
    {"AMD FSR 4 Lite (AA nativo, mais leve)", "AMD FSR 4 Lite (native AA, lighter)", "AMD FSR 4 Lite (AA nativo, más ligero)"},
    {"AMD FSR 3.1 (AA nativo, o mais leve)", "AMD FSR 3.1 (native AA, lightest)", "AMD FSR 3.1 (AA nativo, el más ligero)"},
    {"FSR Frame Generation 2x", "FSR Frame Generation 2x", "FSR Frame Generation 2x"},
    {"FSR 4 em placas que não são AMD usa o modelo INT8 (não oficial, um pouco mais pesado). O Frame Generation é o FSR 3.1 "
     "(o FSR 4 com IA só roda em Radeon RX 9000).",
     "On non-AMD cards FSR 4 uses the INT8 model (unofficial, a bit heavier). Frame Generation is FSR 3.1 "
     "(the AI FSR 4 one runs only on Radeon RX 9000).",
     "En tarjetas que no son AMD, FSR 4 usa el modelo INT8 (no oficial, algo más pesado). El Frame Generation es FSR 3.1 "
     "(el FSR 4 con IA solo funciona en Radeon RX 9000)."},
    {"FSR: os arquivos do AMD FidelityFX ainda não foram instalados (aba Instalação).",
     "FSR: the AMD FidelityFX files are not installed yet (Install tab).",
     "FSR: los archivos de AMD FidelityFX aún no están instalados (pestaña Instalación)."},
    {"DLSS, FSR e Frame Generation precisam do DirectX 12.", "DLSS, FSR and Frame Generation need DirectX 12.",
     "DLSS, FSR y Frame Generation necesitan DirectX 12."},
    {"DLSS Frame Generation 2x", "DLSS Frame Generation 2x", "DLSS Frame Generation 2x"},
    {"NVIDIA Reflex", "NVIDIA Reflex", "NVIDIA Reflex"},
    {"Ligado", "On", "Activado"},
    {"Ligado + Reforçado (Boost)", "On + Boost", "Activado + Boost"},
    {"Reflex reduz o atraso entre o controle e a tela; o Reforçado mantém a placa no clock máximo (mais consumo).",
     "Reflex cuts the delay between the controller and the screen; Boost keeps the card at full clocks (more power).",
     "Reflex reduce el retraso entre el mando y la pantalla; Boost mantiene la tarjeta al máximo reloj (más consumo)."},
    {"O Frame Generation precisa do Reflex: com ele ligado, Desligado vira Ligado.",
     "Frame Generation needs Reflex: with it on, Off becomes On.",
     "Frame Generation necesita Reflex: con él activado, Desactivado pasa a Activado."},
    {"Gera um quadro a mais entre dois do jogo: 30 FPS viram 60 na tela.",
     "Generates an extra frame between two of the game's: 30 FPS become 60 on screen.",
     "Genera un fotograma extra entre dos del juego: 30 FPS pasan a 60 en pantalla."},
    {"DLSS e Frame Generation precisam do DirectX 12.", "DLSS and Frame Generation need DirectX 12.", "DLSS y Frame Generation necesitan DirectX 12."},
    {"DLSS indisponível: precisa de uma placa NVIDIA RTX.", "DLSS unavailable: needs an NVIDIA RTX card.", "DLSS no disponible: necesita una tarjeta NVIDIA RTX."},
    {"DLSS: placa RTX encontrada, mas os arquivos do DLSS ainda não foram instalados (aba Instalação).",
     "DLSS: RTX card found, but the DLSS files are not installed yet (Install tab).",
     "DLSS: tarjeta RTX encontrada, pero los archivos de DLSS aún no están instalados (pestaña Instalación)."},
    {"Texturas em 4K", "4K textures", "Texturas en 4K"},
    {"Ainda não geradas: aba Instalação.", "Not generated yet: Install tab.", "Aún no generadas: pestaña Instalación."},
    {"Filtragem de texturas", "Texture filtering", "Filtrado de texturas"},
    {"Correção de geometria (PGXP)", "Geometry correction (PGXP)", "Corrección de geometría (PGXP)"},
    {"Velocidade do CD (carregamentos)", "CD speed (loading)", "Velocidad del CD (cargas)"},
    {"Original (1x)", "Original (1x)", "Original (1x)"},
    {"8x (recomendado)", "8x (recommended)", "8x (recomendado)"},
    {"Lê os dados do disco mais rápido: trocas de cena, batalhas e a tela de título carregam antes. Filmes e áudio continuam na velocidade original.",
     "Reads game data from the disc faster: scene changes, battles and the title screen load sooner. Movies and audio keep the original speed.",
     "Lee los datos del disco más rápido: cambios de escena, batallas y la pantalla de título cargan antes. Películas y audio mantienen la velocidad original."},
    {"Ícones de botão", "Button icons", "Iconos de botón"},
    {"Automático (pelo controle conectado)", "Automatic (from the connected controller)", "Automático (según el mando conectado)"},
    {"Controles conectados:", "Connected controllers:", "Mandos conectados:"},
    {"nenhum (teclado)", "none (keyboard)", "ninguno (teclado)"},
    {"Os ícones são feitos das texturas do próprio jogo durante a instalação.",
     "The icons are made from the game's own textures during install.",
     "Los iconos se hacen con las texturas del propio juego durante la instalación."},
    {"Confirmar / cancelar", "Confirm / cancel", "Confirmar / cancelar"},
    {"Japonês (○ confirma)", "Japanese (○ confirms)", "Japonés (○ confirma)"},
    {"Ocidental (✕ / A confirma)", "Western (✕ / A confirms)", "Occidental (✕ / A confirma)"},
    {"Volume", "Volume", "Volumen"},
    {"Áudio de alta qualidade", "High-quality audio", "Audio de alta calidad"},
    {"Música de batalha", "Battle music", "Música de batalla"},
    {"Cheats", "Cheats", "Trucos"},
    {"Travar alinhamento", "Alignment lock", "Bloquear alineamiento"},
    {"Os pontos de alinhamento ganhos não mudam o alinhamento atual (Law / Neutral / Chaos).",
     "Alignment points you earn do not change your current alignment (Law / Neutral / Chaos).",
     "Los puntos de alineamiento ganados no cambian el alineamiento actual (Law / Neutral / Chaos)."},
    {"Dinheiro 999.999", "Money 999,999", "Dinero 999.999"},
    {"O dinheiro vira 999.999 ao começar ou carregar um jogo; gastar funciona normalmente.",
     "Money becomes 999,999 when a game starts or loads; spending works normally.",
     "El dinero pasa a 999.999 al empezar o cargar una partida; gastar funciona normalmente."},
    {"Magnetita 9.999 (travada)", "Magnetite 9,999 (locked)", "Magnetita 9.999 (bloqueada)"},
    {"A magnetita fica sempre em 9.999: não aumenta nem diminui.", "Magnetite stays at 9,999: it never goes up or down.",
     "La magnetita queda siempre en 9.999: no sube ni baja."},
    {"XP ganho em batalhas", "Battle EXP gained", "EXP ganada en combates"},
    {"5 pontos de atributo por nível", "5 attribute points per level", "5 puntos de atributo por nivel"},
    {"Cada nível do personagem principal dá 5 pontos para distribuir nos atributos, em vez de 1.",
     "Each main character level gives 5 points to spend on attributes instead of 1.",
     "Cada nivel del personaje principal da 5 puntos para repartir en los atributos, en vez de 1."},
    {"Drops de inimigos garantidos", "Guaranteed enemy drops", "Drops de enemigos garantizados"},
    {"Todo inimigo que tem um item sempre o deixa ao morrer, e a Magic Stone / Jewel também sai sempre.",
     "Every enemy that carries an item always drops it, and the Magic Stone / Jewel always drops too.",
     "Todo enemigo que lleva un objeto siempre lo suelta, y la Magic Stone / Jewel también sale siempre."},
    {"Fiends garantidos", "Guaranteed fiends", "Fiends garantizados"},
    {"Os inimigos fixos que podem virar um fiend (David, Pale Rider ou Daisoujou, nível 99) sempre viram, em vez de 1 vez em 256.",
     "Fixed enemies that can turn into a fiend (David, Pale Rider or Daisoujou, level 99) always do, instead of 1 time in 256.",
     "Los enemigos fijos que pueden volverse un fiend (David, Pale Rider o Daisoujou, nivel 99) siempre lo hacen, en vez de 1 vez en 256."},
    {"Normal (1x)", "Normal (1x)", "Normal (1x)"},
    {"Valem a partir da próxima vez que o jogo for aberto.", "They apply the next time the game is opened.",
     "Se aplican la próxima vez que se abra el juego."},
    {"Remix de Tonica \u2605GF\u2605", "Remix by Tonica \u2605GF\u2605", "Remix de Tonica \u2605GF\u2605"},
    {"Original", "Original", "Original"},
    {"Combates comuns. Remix: \"Shin Megami Tensei I - Battle Theme [Remix]\", de Tonica \u2605GF\u2605 "
     "(youtu.be/rZcbfJxa5Us).",
     "Common battles. Remix: \"Shin Megami Tensei I - Battle Theme [Remix]\" by Tonica \u2605GF\u2605 "
     "(youtu.be/rZcbfJxa5Us).",
     "Combates comunes. Remix: \"Shin Megami Tensei I - Battle Theme [Remix]\", de Tonica \u2605GF\u2605 "
     "(youtu.be/rZcbfJxa5Us)."},
    {"Disco do jogo (.cue ou .bin)", "Game disc (.cue or .bin)", "Disco del juego (.cue o .bin)"},
    {"Escolher...", "Browse...", "Elegir..."},
    {"Instalar", "Install", "Instalar"},
    {"Reparar / atualizar", "Repair / update", "Reparar / actualizar"},
    {"Cancelar", "Cancel", "Cancelar"},
    {"Use o .cue/.bin do seu próprio disco de Shin Megami Tensei (Japão, SLPS-03170). O patch de tradução inglesa "
     "(ShinMegamiTenseiPS1_English_v1.1.xdelta) é procurado junto do disco ou numa pasta 'translation' ao lado dele.",
     "Use the .cue/.bin of your own Shin Megami Tensei disc (Japan, SLPS-03170). The English translation patch "
     "(ShinMegamiTenseiPS1_English_v1.1.xdelta) is looked for next to the disc or in a 'translation' folder beside it.",
     "Usa el .cue/.bin de tu propio disco de Shin Megami Tensei (Japón, SLPS-03170). El parche de traducción inglesa "
     "(ShinMegamiTenseiPS1_English_v1.1.xdelta) se busca junto al disco o en una carpeta 'translation' a su lado."},
    {"O que este PC tem", "What this PC has", "Lo que tiene este PC"},
    {"Falta: será baixado", "Missing: will be downloaded", "Falta: se descargará"},
    {"Python 3.11 ou mais novo", "Python 3.11 or newer", "Python 3.11 o más reciente"},
    {"Placa com DirectX 12", "DirectX 12 graphics card", "Tarjeta con DirectX 12"},
    {"Falta: atualize o driver da placa de vídeo", "Missing: update the graphics driver", "Falta: actualiza el controlador de vídeo"},
    {"Espaço livre (uns 10 GB)", "Free space (about 10 GB)", "Espacio libre (unos 10 GB)"},
    {"Pouco espaço: libere uns 10 GB", "Low space: free about 10 GB", "Poco espacio: libera unos 10 GB"},
    {"FFmpeg (música)", "FFmpeg (music)", "FFmpeg (música)"},
    {"Remix da música de batalha", "Battle music remix", "Remix de la música de batalla"},
    {"Falta music\\battle_remix.mp3 (toca a original)", "Missing music\\battle_remix.mp3 (original plays)", "Falta music\\battle_remix.mp3 (suena la original)"},
    {"Falta: será feito na instalação", "Missing: made during install", "Falta: se hará en la instalación"},
    {"Não se aplica (sem placa RTX)", "Not applicable (no RTX card)", "No aplica (sin tarjeta RTX)"},
    {"Disco traduzido para inglês", "Disc translated to English", "Disco traducido al inglés"},
    {"Jogo recompilado", "Recompiled game", "Juego recompilado"},
    {"Texturas 4K", "4K textures", "Texturas 4K"},
    {"Baixar as texturas em 4K", "Download the 4K textures", "Descargar las texturas en 4K"},
    {"Baixa mais uns 2 GB e precisa de uns 10 GB livres.",
     "Downloads about 2 GB more and needs about 10 GB free.",
     "Descarga unos 2 GB más y necesita unos 10 GB libres."},
    {"Instala só o jogo, com as texturas originais: mais rápido e uns 4 GB livres. "
     "Dá para baixar as texturas depois, marcando a opção e clicando em Reparar / atualizar.",
     "Installs only the game, with the original textures: faster and about 4 GB free. "
     "You can download the textures later by ticking the option and clicking Repair / update.",
     "Instala solo el juego, con las texturas originales: más rápido y unos 4 GB libres. "
     "Puedes descargar las texturas después marcando la opción y pulsando Reparar / actualizar."},
    {"Não serão baixadas (opção desligada)", "Will not be downloaded (option off)", "No se descargarán (opción desactivada)"},
    {"Espaço livre (uns 4 GB)", "Free space (about 4 GB)", "Espacio libre (unos 4 GB)"},
    {"Pouco espaço: libere uns 4 GB", "Low space: free about 4 GB", "Poco espacio: libera unos 4 GB"},
    {"Toolchain (clang, CMake, Ninja)", "Toolchain (clang, CMake, Ninja)", "Toolchain (clang, CMake, Ninja)"},
    {"Placa de vídeo", "Graphics card", "Tarjeta gráfica"},
    {"Instalando...", "Installing...", "Instalando..."},
    {"Instalação concluída.", "Install finished.", "Instalación terminada."},
    {"A instalação falhou: ", "The install failed: ", "La instalación falló: "},
    {"Ver log", "View log", "Ver log"},
    {"JOGAR", "PLAY", "JUGAR"},
    {"Salvar ajustes", "Save settings", "Guardar ajustes"},
    {"Sair", "Quit", "Salir"},
    {"Ajustes salvos.", "Settings saved.", "Ajustes guardados."},
    {"Não foi possível gravar kongo.ini", "Could not write kongo.ini", "No se pudo escribir kongo.ini"},
    {"O jogo ainda não está instalado: abra a aba Instalação.", "The game is not installed yet: open the Install tab.",
     "El juego aún no está instalado: abre la pestaña Instalación."},
    {"Pronto. Ajustes em kongo.ini", "Ready. Settings in kongo.ini", "Listo. Ajustes en kongo.ini"},
    {"Não foi possível abrir o jogo.", "Could not start the game.", "No se pudo abrir el juego."},
    {"Não inclui arquivos do jogo: use somente a sua própria cópia. Projeto de fãs gratuito, sem relação com Atlus, "
     "SEGA ou Sony. Tradução inglesa: Tom, Fothsid e FlashPV. Remix da música de batalha: Tonica \u2605GF\u2605. Base: PSXRecomp (PolyForm Noncommercial).",
     "Includes no game files: use only your own copy. Free fan project, not affiliated with Atlus, SEGA or Sony. "
     "English translation: Tom, Fothsid and FlashPV. Battle music remix: Tonica \u2605GF\u2605. Base: PSXRecomp (PolyForm Noncommercial).",
     "No incluye archivos del juego: usa solo tu propia copia. Proyecto de fans gratuito, sin relación con Atlus, SEGA "
     "ni Sony. Traducción inglesa: Tom, Fothsid y FlashPV. Remix de la música de batalla: Tonica \u2605GF\u2605. Base: PSXRecomp (PolyForm Noncommercial)."},
    {"Igual à tela", "Match the screen", "Igual que la pantalla"},
    {"Suave (bilinear)", "Smooth (bilinear)", "Suave (bilineal)"},
    {"Nítida (original)", "Sharp (original)", "Nítida (original)"},
    {"Estável", "Stable", "Estable"},
    {"30 FPS (original)", "30 FPS (original)", "30 FPS (original)"},
    {"60 FPS (nativo, em desenvolvimento)", "60 FPS (native, in development)", "60 FPS (nativo, en desarrollo)"},
    {"(precisa de instalação)", "(needs install)", "(necesita instalación)"},
    {"ok", "ok", "ok"},
    {"Zona morta do analógico", "Analog stick dead zone", "Zona muerta del analógico"},
    {"Quanto o analógico precisa ser inclinado para contar como direcional. Maior = menos sensível.",
     "How far the stick must be tilted to count as the D-pad. Higher = less sensitive.",
     "Cuánto hay que inclinar el analógico para que cuente como cruceta. Mayor = menos sensible."},
};
static const char *T(const char *pt) {
    if (g_lang == 0) return pt;
    for (auto &e : k_tr) if (!strcmp(e[0], pt)) return e[g_lang];
    return pt;
}

// ---------------------------------------------------------------- paths and settings
static std::string g_root;
static std::string path(const char *rel) { return g_root + "\\" + rel; }
static bool exists(const std::string &p) { return GetFileAttributesA(p.c_str()) != INVALID_FILE_ATTRIBUTES; }


// internal resolution: PSXRecomp [video] internal_resolution choices (player_settings.h); "display" = match the screen
static const char *const k_res_ini[] = {"display", "1x", "2x", "3x", "4x", "6x", "8x", "720p", "1080p", "1440p", "4k"};
static const int k_nres = 11;
static const char *const k_res_ui[] = {"", "1x - 320x240 (PS1)", "2x - 640x480", "3x - 960x720", "4x - 1280x960",
                                       "6x - 1920x1440", "8x - 2560x1920", "720p", "1080p", "1440p", "4K (2160p)"};
static const char *const k_wins[] = {"1280x720", "1600x900", "1920x1080", "2560x1440", "3840x2160"};
static const char *const k_dlss_ini[] = {"off", "dlaa"};  // DLAA only (user 2026-12-07)
static const char *const k_api_ini[] = {"opengl", "d3d12", "d3d12native"};  // T075: 2 = native D3D12 renderer
static const char *const k_fsr_mode_ini[] = {"native", "quality"};           // T075: native renderer FSR 3.1
static const char *const k_reflex_ini[] = {"off", "on", "boost"};  // NVIDIA Reflex Low Latency (user 2026-12-07)
static const char *const k_tech_ini[] = {"dlss", "fsr"};             // T072: NVIDIA DLSS or AMD FSR
static const char *const k_fsr_model_ini[] = {"int8", "lite", "fsr3"};  // T072: FSR 4 INT8 / INT8 Lite / FSR 3.1
static const int k_xp_mult[] = {1, 3, 5, 10, 16, 99, 255, 9999};  // T073
static const int k_disc_speed[] = {1, 2, 4, 8, 16};         // T078 (kongo_loading.c)
static const char *const k_tex_ini[] = {"nearest", "bilinear", "stable"};
static const char *const k_icon_ini[] = {"auto", "xbox", "ps4", "ps5", "switch", "keyboard"};
static const char *const k_icon_ui[] = {"", "Xbox", "PlayStation 4", "PlayStation 5", "Nintendo Switch", "Teclado"};

struct Cfg {
    int lang = 0, res = 0, win = 2, fullscreen = 1, fps60 = 1, vsync = 1, dlss = 0, tex4k = 1, texfilter = 1, pgxp = 1;
    int api = 1, fg = 1;  // T050: DirectX 12 presentation, DLSS Frame Generation 2x
    int reflex = 1;       // 0 off, 1 on, 2 on + boost
    int tech = -1;        // T072: 0 DLSS, 1 FSR, -1 = DLSS on an RTX card with its files, else FSR
    int fsr_model = 0;    // T072: FSR AA on cards that are not AMD (k_fsr_model_ini)
    int fsr_mode = 0;     // T075: native renderer, FSR 3.1 native AA / Quality (k_fsr_mode_ini)
    int icons = 0, confirm_west = 1, volume = 100, spu_hq = 1, stick_dz = 50;  // stick_dz: % of stick travel
    int inst_tex = 1;     // the install downloads the 4K texture pack (off: the game's own textures, less space)
    int battle_remix = 1;  // T071: 0 original battle music, 1 remix
    int disc_speed = 3;    // T078: index in k_disc_speed (8x)
    int cheat_align = 0, cheat_macca = 0, cheat_mag = 0, cheat_xp = 0, cheat_points = 0, cheat_drops = 0, cheat_fiends = 0;  // T073 (cheat_xp: index in k_xp_mult)
    std::string disc;
};
static Cfg g;

static int find(const char *const *list, int n, const char *v) {
    for (int i = 0; i < n; i++) if (!strcmp(list[i], v)) return i;
    return -1;
}
static void load() {
    FILE *f = fopen(path("kongo.ini").c_str(), "r");
    if (!f) return;
    char line[1024];
    while (fgets(line, sizeof line, f)) {
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        char *k = line, *v = eq + 1;
        v[strcspn(v, "\r\n")] = 0;
        auto pick = [&](const char *name, int &dst, const char *const *list, int n) {
            if (strcmp(k, name)) return;
            int i = find(list, n, v);
            if (i >= 0) dst = i;
        };
        auto num = [&](const char *name, int &dst) { if (!strcmp(k, name)) dst = atoi(v); };
        static const char *const langs[] = {"pt-BR", "en", "es"};
        pick("launcher_lang", g.lang, langs, 3);
        pick("internal_resolution", g.res, k_res_ini, k_nres);
        pick("window", g.win, k_wins, 5);
        pick("dlss", g.dlss, k_dlss_ini, 2);
        if (!strcmp(k, "dlss") && !strcmp(v, "quality")) g.dlss = 1;  // old setting: upscaling modes are gone
        pick("present_api", g.api, k_api_ini, 3);
        pick("fsr_mode", g.fsr_mode, k_fsr_mode_ini, 2);
        num("frame_generation", g.fg);
        pick("reflex", g.reflex, k_reflex_ini, 3);
        pick("upscaler", g.tech, k_tech_ini, 2);
        pick("fsr_model", g.fsr_model, k_fsr_model_ini, 3);
        pick("texture_filtering", g.texfilter, k_tex_ini, 3);
        pick("button_icons", g.icons, k_icon_ini, 6);
        num("fullscreen", g.fullscreen); num("fps60", g.fps60); num("vsync", g.vsync); num("textures_4k", g.tex4k);
        num("pgxp", g.pgxp); num("confirm_west", g.confirm_west); num("volume", g.volume); num("spu_hq", g.spu_hq); num("stick_deadzone", g.stick_dz); num("battle_remix", g.battle_remix);
        num("install_textures", g.inst_tex);
        num("cheat_alignment_lock", g.cheat_align); num("cheat_macca", g.cheat_macca); num("cheat_magnetite", g.cheat_mag);
        num("cheat_level_points", g.cheat_points); num("cheat_drops", g.cheat_drops); num("cheat_fiends", g.cheat_fiends);
        if (!strcmp(k, "cheat_exp_multiplier")) {
            for (int i = 0; i < 8; i++) if (atoi(v) == k_xp_mult[i]) g.cheat_xp = i;
        }
        if (!strcmp(k, "disc_speed")) {
            for (int i = 0; i < 5; i++) if (atoi(v) == k_disc_speed[i]) g.disc_speed = i;
        }
        if (!strcmp(k, "disc")) g.disc = v;
    }
    fclose(f);
    g_lang = g.lang;
}
static bool save() {
    static const char *const langs[] = {"pt-BR", "en", "es"};
    FILE *f = fopen(path("kongo.ini").c_str(), "w");
    if (!f) return false;
    fprintf(f, "# Kongo launcher settings (written by SMT1.exe)\n");
    fprintf(f, "launcher_lang=%s\ninternal_resolution=%s\nwindow=%s\nfullscreen=%d\nfps60=%d\nvsync=%d\ndlss=%s\n",
            langs[g.lang], k_res_ini[g.res], k_wins[g.win], g.fullscreen, g.fps60, g.vsync, k_dlss_ini[g.dlss]);
    fprintf(f, "present_api=%s\nframe_generation=%d\nreflex=%s\n", k_api_ini[g.api], g.fg, k_reflex_ini[g.reflex]);
    if (g.tech >= 0) fprintf(f, "upscaler=%s\n", k_tech_ini[g.tech]);
    fprintf(f, "fsr_model=%s\nfsr_mode=%s\n", k_fsr_model_ini[g.fsr_model], k_fsr_mode_ini[g.fsr_mode]);
    fprintf(f, "textures_4k=%d\ntexture_filtering=%s\npgxp=%d\nbutton_icons=%s\nconfirm_west=%d\nvolume=%d\nspu_hq=%d\nstick_deadzone=%d\nbattle_remix=%d\ndisc=%s\n",
            g.tex4k, k_tex_ini[g.texfilter], g.pgxp, k_icon_ini[g.icons], g.confirm_west, g.volume, g.spu_hq, g.stick_dz,
            g.battle_remix, g.disc.c_str());
    fprintf(f, "cheat_alignment_lock=%d\ncheat_macca=%d\ncheat_magnetite=%d\ncheat_exp_multiplier=%d\ncheat_level_points=%d\n"
               "cheat_drops=%d\ncheat_fiends=%d\n",
            g.cheat_align, g.cheat_macca, g.cheat_mag, k_xp_mult[g.cheat_xp], g.cheat_points, g.cheat_drops, g.cheat_fiends);
    fprintf(f, "disc_speed=%d\ninstall_textures=%d\n", k_disc_speed[g.disc_speed], g.inst_tex);
    fclose(f);
    return true;
}

// ---------------------------------------------------------------- what this PC has (the installer's checklist)
static std::string g_gpu;
static bool g_rtx, g_amd;
static void detect_gpu() {  // DXGI: the first hardware adapter; RTX = NVIDIA (0x10DE) with "RTX" in its name
    IDXGIFactory1 *fac = NULL;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void **)&fac))) return;
    IDXGIAdapter1 *a = NULL;
    for (UINT i = 0; fac->EnumAdapters1(i, &a) != DXGI_ERROR_NOT_FOUND; i++) {
        DXGI_ADAPTER_DESC1 d;
        a->GetDesc1(&d);
        a->Release();
        if (d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue;
        char name[128];
        WideCharToMultiByte(CP_UTF8, 0, d.Description, -1, name, sizeof name, NULL, NULL);
        if (g_gpu.empty()) { g_gpu = name; g_amd = d.VendorId == 0x1002; }
        if (d.VendorId == 0x10DE && strstr(name, "RTX")) { g_rtx = true; g_gpu = name; break; }
    }
    fac->Release();
}
static bool on_path(const char *exe) {
    char buf[MAX_PATH];
    if (!SearchPathA(NULL, exe, NULL, MAX_PATH, buf, NULL)) return false;
    return !strstr(buf, "WindowsApps");  // (the Store's python.exe stub only opens the Store)
}
// exit code 0 of a hidden command (5 s at most)
static bool run_ok(std::string cmd) {
    STARTUPINFOA si{sizeof si};
    PROCESS_INFORMATION pi{};
    std::vector<char> c(cmd.begin(), cmd.end());
    c.push_back(0);
    if (!CreateProcessA(NULL, c.data(), NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) return false;
    DWORD rc = 1;
    if (WaitForSingleObject(pi.hProcess, 5000) == WAIT_OBJECT_0) GetExitCodeProcess(pi.hProcess, &rc);
    else TerminateProcess(pi.hProcess, 1);
    CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
    return rc == 0;
}
// PSXRecomp needs Python 3.11+: an older Python on PATH does not count (install_common.ps1 Get-PythonExe)
static bool have_python() {  // the same search as install_common.ps1 Get-PythonExe: every candidate is run, not trusted
    static const char *ver = " -c \"import sys; sys.exit(0 if sys.version_info >= (3, 11) else 1)\"";
    std::vector<std::string> cands;
    // every python.exe / py.exe on PATH: an old or broken one (a venv without pyvenv.cfg) may come before a good one
    if (const char *pe = getenv("PATH")) {
        std::string all = pe;
        size_t a = 0;
        while (a <= all.size()) {
            size_t b = all.find(';', a);
            if (b == std::string::npos) b = all.size();
            std::string d = all.substr(a, b - a);
            a = b + 1;
            if (d.empty() || d.find("WindowsApps") != std::string::npos) continue;  // (the Store alias opens the Store)
            if (d.back() != '\\') d += '\\';
            for (const char *exe : {"python.exe", "python3.exe", "py.exe"}) if (exists(d + exe)) cands.push_back(d + exe);
        }
    }
    for (const char *env : {"LOCALAPPDATA", "ProgramFiles", "ProgramFiles(x86)"}) {
        const char *v = getenv(env);
        if (!v) continue;
        const std::string base = std::string(v) + (strcmp(env, "LOCALAPPDATA") ? "\\" : "\\Programs\\Python\\");
        WIN32_FIND_DATAA fd;
        HANDLE h = FindFirstFileA((base + "Python3*").c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) continue;
        do if (exists(base + fd.cFileName + "\\python.exe")) cands.push_back(base + fd.cFileName + "\\python.exe");
        while (FindNextFileA(h, &fd));
        FindClose(h);
    }
    for (auto &c : cands) if (run_ok("\"" + c + "\"" + ver)) return true;
    return false;
}
static bool have_d3d12() {  // a hardware DirectX 12 device at feature level 11.0 (what both renderers create)
    HMODULE m = LoadLibraryA("d3d12.dll");
    if (!m) return false;
    auto create = (PFN_D3D12_CREATE_DEVICE)(void *)GetProcAddress(m, "D3D12CreateDevice");
    const bool ok = create && SUCCEEDED(create(NULL, D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device), NULL));
    FreeLibrary(m);
    return ok;
}
static bool enough_space() {  // the same limits as install_run.ps1
    ULARGE_INTEGER fr;
    if (!GetDiskFreeSpaceExA(g_root.c_str(), &fr, NULL, NULL)) return true;
    const unsigned long long need = exists(path("textures\\SLPS-03170\\replacements")) || !g.inst_tex ? 4ull : 10ull;
    return fr.QuadPart >= need << 30;
}
static bool have_toolchain() {
    char *up = getenv("USERPROFILE");
    return up && exists(std::string(up) + "\\.local\\share\\retcomm\\toolchains\\cmake-clang-v1");
}
static std::string game_exe() {  // the recompiled program (port\Kongo\build-release\*.exe)
    WIN32_FIND_DATAA fd;
    std::string dir = path("port\\Kongo\\build-release\\");
    HANDLE h = FindFirstFileA((dir + "*.exe").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return "";
    std::string best;
    do {
        std::string n = fd.cFileName;
        if (n.find("test") == std::string::npos && n.find("psxrecomp") == std::string::npos) { best = dir + n; break; }
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    return best;
}
static bool have_dlss_files() {  // next to the game exe, where kongo_d3d12.cpp loads Streamline from (T050)
    const std::string d = path("port\\Kongo\\build-release\\");
    return exists(d + "sl.interposer.dll") && exists(d + "nvngx_dlss.dll") && exists(d + "nvngx_dlssg.dll");
}
static bool have_fsr_files() {  // next to the game exe, where kongo_fsr.cpp loads them from (T072)
    const std::string d = path("port\\Kongo\\build-release\\");
    return exists(d + "amd_fidelityfx_loader_dx12.dll") && exists(d + "amd_fidelityfx_upscaler_dx12.dll") &&
           exists(d + "amd_fidelityfx_framegeneration_dx12.dll");
}
// T072: which technology the game gets (0 DLSS, 1 FSR, -1 none)
static int tech_in_use() {
    if (g.api == 2) return have_fsr_files() ? 1 : -1;  // T075: the native renderer has FSR 3.1 only (no DLSS)
    const bool dlss = g_rtx && have_dlss_files(), fsr = have_fsr_files();
    if (dlss && (g.tech == 0 || (g.tech < 0) || !fsr)) return 0;
    return fsr ? 1 : -1;
}
static bool have_tex4k() { return exists(path("textures\\SLPS-03170\\replacements")); }

struct Check { const char *what; bool ok; const char *missing; };
static std::vector<Check> g_checks;
static void refresh_checks() {
    g_checks.clear();
    g_checks.push_back({"Placa com DirectX 12", have_d3d12(), "Falta: atualize o driver da placa de vídeo"});
    const bool small = have_tex4k() || !g.inst_tex;
    g_checks.push_back({small ? "Espaço livre (uns 4 GB)" : "Espaço livre (uns 10 GB)", enough_space(),
                        small ? "Pouco espaço: libere uns 4 GB" : "Pouco espaço: libere uns 10 GB"});
    g_checks.push_back({"Python 3.11 ou mais novo", have_python(), "Falta: será baixado"});
    g_checks.push_back({"Git", on_path("git.exe"), "Falta: será baixado"});
    g_checks.push_back({"PSXRecomp", exists(path("third_party\\psxrecomp\\psxrecomp_cli.py")), "Falta: será baixado"});
    g_checks.push_back({"Toolchain (clang, CMake, Ninja)", have_toolchain(), "Falta: será baixado"});
    g_checks.push_back({"Disco traduzido para inglês", exists(path("disc\\smt1_en.bin")), "Falta: será feito na instalação"});
    g_checks.push_back({"Jogo recompilado", !game_exe().empty(), "Falta: será feito na instalação"});
    g_checks.push_back({"FFmpeg (música)", exists(path("third_party\\ffmpeg")), "Falta: será baixado"});
    g_checks.push_back({"Remix da música de batalha", exists(path("port\\Kongo\\build-release\\music\\battle_remix.kbgm")),
                        exists(path("music\\battle_remix.mp3")) ? "Falta: será feito na instalação" : "Falta music\\battle_remix.mp3 (toca a original)"});
    g_checks.push_back({"Texturas 4K", have_tex4k(), g.inst_tex ? "Falta: será baixado" : "Não serão baixadas (opção desligada)"});
    g_checks.push_back({"DLSS (NVIDIA RTX)", have_dlss_files(), g_rtx ? "Falta: será baixado" : "Não se aplica (sem placa RTX)"});
    g_checks.push_back({"AMD FSR (FidelityFX)", have_fsr_files(), "Falta: será baixado"});
}

// ---------------------------------------------------------------- the install run (tools\install_run.ps1)
static std::mutex g_ilock;
static std::vector<std::string> g_ilog;
static std::string g_istep, g_ifail;
static std::atomic<int> g_istate{0};  // 0 idle, 1 running, 2 done, 3 failed
static HANDLE g_iproc;
static const char *const k_steps[] = {"disc", "tools", "translation", "framework", "recompile", "build", "music", "dlss", "fsr", "packs"};
static const char *const k_steps_ui[] = {"Conferindo o disco", "Ferramentas (Python, Git)", "Aplicando a tradução inglesa",
                                         "Baixando o PSXRecomp e a toolchain", "Recompilando o jogo", "Compilando o programa",
                                         "Música de batalha", "DLSS", "AMD FSR", "Baixando o pacote HD"};
static const int k_nsteps = sizeof k_steps / sizeof *k_steps;

static void install_thread(std::string cmd) {
    SECURITY_ATTRIBUTES sa{sizeof sa, NULL, TRUE};
    HANDLE rd, wr;
    if (!CreatePipe(&rd, &wr, &sa, 0)) { g_istate = 3; return; }
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOA si{sizeof si};
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = si.hStdError = wr;
    PROCESS_INFORMATION pi{};
    std::vector<char> c(cmd.begin(), cmd.end());
    c.push_back(0);
    if (!CreateProcessA(NULL, c.data(), NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, g_root.c_str(), &si, &pi)) {
        CloseHandle(rd); CloseHandle(wr);
        std::lock_guard<std::mutex> l(g_ilock);
        g_ifail = "powershell.exe";
        g_istate = 3;
        return;
    }
    CloseHandle(wr);
    g_iproc = pi.hProcess;
    FILE *log = fopen(path("build\\install.log").c_str(), "w");
    std::string acc;
    char buf[4096];
    DWORD n;
    while (ReadFile(rd, buf, sizeof buf, &n, NULL) && n) {
        acc.append(buf, n);
        size_t p;
        while ((p = acc.find('\n')) != std::string::npos) {
            std::string line = acc.substr(0, p);
            acc.erase(0, p + 1);
            while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
            if (log) { fprintf(log, "%s\n", line.c_str()); fflush(log); }
            std::lock_guard<std::mutex> l(g_ilock);
            if (!line.compare(0, 7, "@@STEP ")) g_istep = line.substr(7);
            else if (!line.compare(0, 7, "@@FAIL ")) g_ifail = line.substr(7);
            else if (line == "@@DONE") g_istep = "@@DONE";
            g_ilog.push_back(line);
            if (g_ilog.size() > 400) g_ilog.erase(g_ilog.begin());
        }
    }
    CloseHandle(rd);
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD rc = 1;
    GetExitCodeProcess(pi.hProcess, &rc);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    g_iproc = NULL;
    if (log) fclose(log);
    std::lock_guard<std::mutex> l(g_ilock);
    g_istate = rc == 0 && g_istep == "@@DONE" ? 2 : 3;
    if (g_istate == 3 && g_ifail.empty()) g_ifail = "exit " + std::to_string(rc);
}
static void install_start() {
    CreateDirectoryA(path("build").c_str(), NULL);
    {
        std::lock_guard<std::mutex> l(g_ilock);
        g_ilog.clear(); g_istep.clear(); g_ifail.clear();
    }
    g_istate = 1;
    std::string cmd = "powershell.exe -NoProfile -ExecutionPolicy Bypass -File \"" + path("tools\\install_run.ps1") +
                      "\" -Disc \"" + g.disc + "\"" + (g.inst_tex ? "" : " -NoTextures");
    std::thread(install_thread, cmd).detach();
}
static void install_cancel() {
    if (g_iproc) {  // (the whole tree: powershell, python, cmake, clang...)
        std::string c = "taskkill /F /T /PID " + std::to_string(GetProcessId(g_iproc));
        STARTUPINFOA si{sizeof si};
        PROCESS_INFORMATION pi{};
        std::vector<char> b(c.begin(), c.end());
        b.push_back(0);
        if (CreateProcessA(NULL, b.data(), NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
            WaitForSingleObject(pi.hProcess, 5000);
            CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
        }
    }
}

// ---------------------------------------------------------------- the game: settings.toml for the PSXRecomp runtime
static bool write_runtime_settings(const std::string &exe) {
    std::string dir = exe.substr(0, exe.find_last_of('\\'));
    FILE *f = fopen((dir + "\\settings.toml").c_str(), "w");
    if (!f) return false;
    // (keys from PSXRecomp recompiler/src/player_settings.h and config_loader.cpp, UserSettings)
    fprintf(f, "# Written by the Kongo launcher on every Play (edit kongo.ini or use the launcher)\nsettings_format = 2\n\n[video]\n");
    fprintf(f, "internal_resolution = \"%s\"\n", k_res_ini[g.res]);
    fprintf(f, "window_width = %d\n", atoi(k_wins[g.win]));  // the height follows the 4:3 game image
    fprintf(f, "fullscreen = %d\n", g.fullscreen ? 1 : 0);   // 1 = borderless desktop fullscreen
    fprintf(f, "vsync = \"%s\"\n", g.vsync ? "on" : "off");
    fprintf(f, "texture_filtering = \"%s\"\n", k_tex_ini[g.texfilter]);
    fprintf(f, "geometry_correction = %s\nperspective_texturing = %s\n", g.pgxp ? "true" : "false", g.pgxp ? "true" : "false");
    fprintf(f, "\n[audio]\nvolume = %d\nspu_hq = %s\n", g.volume, g.spu_hq ? "true" : "false");
    // the game is digital: the left stick folds onto the D-pad past this much travel (raw SDL axis units)
    fprintf(f, "\n[controller]\np1_deadzone = %d\n", g.stick_dz * 32767 / 100);
    fclose(f);
    return true;
}
// Confirm button: the game confirms with ○ and cancels with ✕ (Japanese layout). "Western" swaps them in the runtime's
// maps, so the bottom face button (✕ on PlayStation, A on Xbox; SDL "a") and the X key confirm. Only the cross/circle
// lines are rewritten: every other binding the player made stays as it is. The files exist after the first run.
static void rewrite_lines(const std::string &file, bool aligned, const char *cross_val, const char *circle_val) {
    FILE *f = fopen(file.c_str(), "r");
    if (!f) return;
    std::string out;
    char line[512];
    while (fgets(line, sizeof line, f)) {
        std::string l = line;
        auto is_key = [&](const char *k) {
            size_t n = strlen(k);
            return !l.compare(0, n, k) && l.size() > n && (l[n] == ' ' || l[n] == '=');
        };
        // (keybinds.ini aligns its values in a column; input.ini uses "key = value")
        if (is_key("cross")) l = std::string(aligned ? "cross     = " : "cross = ") + cross_val + "\n";
        else if (is_key("circle")) l = std::string(aligned ? "circle    = " : "circle = ") + circle_val + "\n";
        out += l;
    }
    fclose(f);
    f = fopen(file.c_str(), "w");
    if (!f) return;
    fputs(out.c_str(), f);
    fclose(f);
}
static void write_confirm_layout(const std::string &dir) {
    bool west = g.confirm_west != 0;
    // input.ini [mapping] (controllers):  cross = a / circle = b  is the original layout
    rewrite_lines(dir + "\\input.ini", false, west ? "b" : "a", west ? "a" : "b");
    // keybinds.ini (keyboard, every player): X = cross / S = circle is the original layout
    rewrite_lines(dir + "\\keybinds.ini", true, west ? "S" : "X", west ? "X" : "S");
}
// AI textures (T041): PSXRecomp's HD texture pack mod reads mods/state.toml (format 2, docs MOD_PACKAGES.md). Kongo uses
// no other mod selection, so the launcher owns the file and rewrites it on every Play. OpenGL shows replacements.
static void write_mod_state(const std::string &dir) {
    std::string pack = path("textures\\SLPS-03170");
    for (char &ch : pack) if (ch == '\\') ch = '/';
    bool on = g.tex4k && have_tex4k();
    CreateDirectoryA((dir + "\\mods").c_str(), NULL);
    FILE *f = fopen((dir + "\\mods\\state.toml").c_str(), "w");
    if (!f) return;
    fprintf(f, "# Written by the Kongo launcher on every Play\nformat_version = 2\n\n"
               "[[package]]\nid = \"psx.enhancement.hd-textures\"\nversion = \"1.0.0\"\n\n"
               "[[feature]]\npackage_id = \"psx.enhancement.hd-textures\"\nid = \"hd-textures\"\nenabled = %s\n\n"
               "[feature.values]\nreplacements = \"true\"\ndump = \"false\"\n\n"
               "[feature.resources]\npack = \"%s\"\n", on ? "true" : "false", pack.c_str());
    fclose(f);
}
static std::string g_status;
static bool launch() {
    std::string exe = game_exe();
    if (exe.empty() || !save() || !write_runtime_settings(exe)) { g_status = T("Não foi possível abrir o jogo."); return false; }
    // Settings the runtime does not read from settings.toml yet travel as environment (Kongo runtime hooks, T020-T050)
    SetEnvironmentVariableA("KONGO_FPS", g.fps60 ? "60" : "30");
    const int tech = g.api >= 1 ? tech_in_use() : -1;  // DLSS / FSR need DirectX 12
    const bool rtx = tech == 0;
    const bool native = g.api == 2;   // T075: the native D3D12 renderer (no OpenGL, so no present override)
    SetEnvironmentVariableA("KONGO_PRESENT", native ? "opengl" : k_api_ini[g.api]);
    SetEnvironmentVariableA("KONGO_VSYNC", g.vsync ? "1" : "0");
    SetEnvironmentVariableA("KONGO_UPSCALER", tech == 1 ? "fsr" : "dlss");
    SetEnvironmentVariableA("KONGO_DLSS", tech >= 0 ? k_dlss_ini[g.dlss] : "off");  // (AA on / off, for either)
    SetEnvironmentVariableA("KONGO_FG", tech >= 0 && g.fg ? "2" : "off");
    SetEnvironmentVariableA("KONGO_REFLEX", rtx ? k_reflex_ini[g.reflex] : "off");
    SetEnvironmentVariableA("KONGO_FSR_MODEL", native ? "fsr3" : k_fsr_model_ini[g.fsr_model]);
    SetEnvironmentVariableA("KONGO_FSR_MODE", k_fsr_mode_ini[g.fsr_mode]);
    SetEnvironmentVariableA("KONGO_DLSS_PRESET", "K");
    SetEnvironmentVariableA("KONGO_BUTTON_ICONS", k_icon_ini[g.icons]);
    SetEnvironmentVariableA("KONGO_CONFIRM_WEST", g.confirm_west ? "1" : "0");
    SetEnvironmentVariableA("KONGO_BATTLE_MUSIC", g.battle_remix ? "remix" : "original");
    SetEnvironmentVariableA("KONGO_DISC_SPEED", std::to_string(k_disc_speed[g.disc_speed]).c_str());  // T078
    SetEnvironmentVariableA("KONGO_CHEAT_ALIGN", g.cheat_align ? "1" : "0");  // T073
    SetEnvironmentVariableA("KONGO_CHEAT_MACCA", g.cheat_macca ? "1" : "0");
    SetEnvironmentVariableA("KONGO_CHEAT_MAG", g.cheat_mag ? "1" : "0");
    SetEnvironmentVariableA("KONGO_CHEAT_POINTS", g.cheat_points ? "1" : "0");
    SetEnvironmentVariableA("KONGO_CHEAT_DROPS", g.cheat_drops ? "1" : "0");
    SetEnvironmentVariableA("KONGO_CHEAT_FIENDS", g.cheat_fiends ? "1" : "0");
    SetEnvironmentVariableA("KONGO_CHEAT_XP", std::to_string(k_xp_mult[g.cheat_xp]).c_str());
    std::string dir = exe.substr(0, exe.find_last_of('\\'));
    write_confirm_layout(dir);
    write_mod_state(dir);
    std::string cmd = "\"" + exe + "\" --no-launcher --disc \"" + path("disc\\smt1_en.cue") + "\"";
    cmd += native ? " --renderer d3d12" : " --renderer opengl";
    STARTUPINFOA si{sizeof si};
    PROCESS_INFORMATION pi{};
    std::vector<char> c(cmd.begin(), cmd.end());
    c.push_back(0);
    if (!CreateProcessA(NULL, c.data(), NULL, NULL, FALSE, 0, NULL, dir.c_str(), &si, &pi)) {
        g_status = T("Não foi possível abrir o jogo.");
        return false;
    }
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return true;
}

// ---------------------------------------------------------------- tabs
static float g_scale = 1;
static void combo(const char *label, int *v, const char *const *items, int n) {
    std::vector<const char *> t(n);
    for (int i = 0; i < n; i++) t[i] = T(items[i]);
    ImGui::Combo(T(label), v, t.data(), n);
}
static void tab_graphics() {
    ImGui::PushItemWidth(380 * g_scale);
    const char *res[k_nres];
    res[0] = T("Igual à tela");
    for (int i = 1; i < k_nres; i++) res[i] = k_res_ui[i];
    ImGui::Combo(T("Resolução interna"), &g.res, res, k_nres);
    ImGui::Combo(T("Janela"), &g.win, k_wins, 5);
    bool fs = g.fullscreen, vs = g.vsync, t4 = g.tex4k, pg = g.pgxp;
    ImGui::Checkbox(T("Tela cheia"), &fs);
    ImGui::SameLine(200 * g_scale);
    ImGui::Checkbox(T("V-Sync"), &vs);
    static const char *const fps[] = {"30 FPS (original)", "60 FPS (nativo, em desenvolvimento)"};
    combo("Taxa de quadros", &g.fps60, fps, 2);
    ImGui::Separator();
    static const char *const api[] = {"OpenGL", "OpenGL + DirectX 12 (DLSS / FSR 4)", "DirectX 12 nativo (FSR 3.1, base do Xbox)"};
    combo("API gráfica", &g.api, api, 3);
    // T072: NVIDIA DLSS (RTX) or AMD FSR (any card); the choice only shows when both are installed
    const bool dlss_ok = g_rtx && have_dlss_files(), fsr_ok = have_fsr_files();
    int tech = tech_in_use();
    ImGui::BeginDisabled(g.api != 1);
    if (dlss_ok && fsr_ok && g.api != 2) {
        static const char *const te[] = {"NVIDIA DLSS", "AMD FSR"};
        combo("Tecnologia de imagem", &tech, te, 2);
        g.tech = tech;
    }
    ImGui::EndDisabled();
    ImGui::BeginDisabled(tech < 0 || g.api == 0);
    if (g.api == 2) {
        // T075: FSR 3.1 only: native AA, or Quality (rendered at 1/1.5 and upscaled) for slower cards
        static const char *const aa[] = {"Desligado", "AMD FSR 3.1 (AA nativo, melhor imagem)", "AMD FSR 3.1 Quality (renderiza menor e amplia, mais leve)"};
        int sel = g.dlss ? 1 + g.fsr_mode : 0;
        combo("Anti-aliasing", &sel, aa, 3);
        g.dlss = sel > 0;
        if (sel > 0) g.fsr_mode = sel - 1;
    } else if (tech == 1) {
        // FSR AA: off / on, and on a card that is not AMD the model (INT8, INT8 Lite or FSR 3.1)
        static const char *const aa[] = {"Desligado", "AMD FSR 4 (AA nativo, melhor imagem)", "AMD FSR 4 Lite (AA nativo, mais leve)",
                                         "AMD FSR 3.1 (AA nativo, o mais leve)"};
        int sel = g.dlss ? 1 + (g_amd ? 0 : g.fsr_model) : 0;
        combo("Anti-aliasing", &sel, aa, g_amd ? 2 : 4);
        g.dlss = sel > 0;
        if (sel > 0 && !g_amd) g.fsr_model = sel - 1;
    } else {
        static const char *const dl[] = {"Desligado", "DLAA (resolução nativa, melhor imagem)"};
        combo(tech == 0 ? "DLSS (NVIDIA RTX)" : "Anti-aliasing", &g.dlss, dl, 2);
    }
    bool fg = g.fg;
    ImGui::Checkbox(T(tech == 1 ? "FSR Frame Generation 2x" : "DLSS Frame Generation 2x"), &fg);
    g.fg = fg;
    if (tech != 1 && g.api != 2) {
        static const char *const rf[] = {"Desligado", "Ligado", "Ligado + Reforçado (Boost)"};
        combo("NVIDIA Reflex", &g.reflex, rf, 3);
    }
    ImGui::EndDisabled();
    if (tech < 0) {
        if (g_rtx && !have_dlss_files())
            ImGui::TextColored(ImVec4(1, 0.8f, 0.3f, 1), "%s", T("DLSS: placa RTX encontrada, mas os arquivos do DLSS ainda não foram instalados (aba Instalação)."));
        ImGui::TextColored(ImVec4(1, 0.8f, 0.3f, 1), "%s", T("FSR: os arquivos do AMD FidelityFX ainda não foram instalados (aba Instalação)."));
    } else if (g.api == 0) ImGui::TextDisabled("%s", T("DLSS, FSR e Frame Generation precisam do DirectX 12."));
    else if (g.api == 2) {
        ImGui::PushTextWrapPos(0);
        ImGui::TextDisabled("%s", T("Renderizador DirectX 12 próprio do port (o mesmo do Xbox One X): FSR 3.1 e FSR Frame Generation 3.1. O Frame Generation liga sozinho quando o jogo está a 30 FPS."));
        ImGui::PopTextWrapPos();
    } else if (tech == 1) {
        ImGui::TextDisabled("%s", T("Gera um quadro a mais entre dois do jogo: 30 FPS viram 60 na tela."));
        if (!g_amd) ImGui::PushTextWrapPos(0), ImGui::TextDisabled("%s", T("FSR 4 em placas que não são AMD usa o modelo INT8 (não oficial, um pouco mais pesado). O Frame Generation é o FSR 3.1 "
                                               "(o FSR 4 com IA só roda em Radeon RX 9000).")), ImGui::PopTextWrapPos();
    } else {
        ImGui::TextDisabled("%s %s", T("Preset K forçado."), T("Gera um quadro a mais entre dois do jogo: 30 FPS viram 60 na tela."));
        ImGui::TextDisabled("%s", T("Reflex reduz o atraso entre o controle e a tela; o Reforçado mantém a placa no clock máximo (mais consumo)."));
        if (g.fg && g.reflex == 0) ImGui::TextDisabled("%s", T("O Frame Generation precisa do Reflex: com ele ligado, Desligado vira Ligado."));
    }
    ImGui::Separator();
    ImGui::BeginDisabled(!have_tex4k());
    ImGui::Checkbox(T("Texturas em 4K"), &t4);
    ImGui::EndDisabled();
    if (!have_tex4k()) { ImGui::SameLine(); ImGui::TextDisabled("%s", T("Ainda não geradas: aba Instalação.")); }
    static const char *const tf[] = {"Nítida (original)", "Suave (bilinear)", "Estável"};
    combo("Filtragem de texturas", &g.texfilter, tf, 3);
    ImGui::Checkbox(T("Correção de geometria (PGXP)"), &pg);
    static const char *const ds[] = {"Original (1x)", "2x", "4x", "8x (recomendado)", "16x"};
    combo("Velocidade do CD (carregamentos)", &g.disc_speed, ds, 5);
    ImGui::SetItemTooltip("%s", T("Lê os dados do disco mais rápido: trocas de cena, batalhas e a tela de título carregam antes. Filmes e áudio continuam na velocidade original."));
    g.fullscreen = fs; g.vsync = vs; g.tex4k = t4; g.pgxp = pg;
    ImGui::PopItemWidth();
}
static void tab_controls() {
    ImGui::PushItemWidth(380 * g_scale);
    const char *ic[6];
    ic[0] = T("Automático (pelo controle conectado)");
    for (int i = 1; i < 6; i++) ic[i] = T(k_icon_ui[i]);
    ImGui::Combo(T("Ícones de botão"), &g.icons, ic, 6);
    static const char *const cw[] = {"Japonês (○ confirma)", "Ocidental (✕ / A confirma)"};
    combo("Confirmar / cancelar", &g.confirm_west, cw, 2);
    ImGui::SliderInt(T("Zona morta do analógico"), &g.stick_dz, 10, 80, "%d%%");
    ImGui::SetItemTooltip("%s", T("Quanto o analógico precisa ser inclinado para contar como direcional. Maior = menos sensível."));
    ImGui::PopItemWidth();
    ImGui::TextDisabled("%s", T("Os ícones são feitos das texturas do próprio jogo durante a instalação."));
    ImGui::Separator();
    ImGui::Text("%s", T("Controles conectados:"));
    int n = 0;
    SDL_JoystickID *ids = SDL_GetGamepads(&n);
    if (!n) ImGui::BulletText("%s", T("nenhum (teclado)"));
    for (int i = 0; i < n; i++) {
        const char *kind;
        switch (SDL_GetGamepadTypeForID(ids[i])) {
        case SDL_GAMEPAD_TYPE_XBOX360: case SDL_GAMEPAD_TYPE_XBOXONE: kind = "Xbox"; break;
        case SDL_GAMEPAD_TYPE_PS4: kind = "PlayStation 4"; break;
        case SDL_GAMEPAD_TYPE_PS5: kind = "PlayStation 5"; break;
        case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO: case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR:
        case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT: case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT: kind = "Nintendo Switch"; break;
        default: kind = "SDL";
        }
        const char *name = SDL_GetGamepadNameForID(ids[i]);
        ImGui::BulletText("%s  [%s]", name ? name : "?", kind);
    }
    SDL_free(ids);
}
static void tab_audio() {
    ImGui::PushItemWidth(380 * g_scale);
    ImGui::SliderInt(T("Volume"), &g.volume, 0, 100, "%d%%");
    bool hq = g.spu_hq;
    ImGui::Checkbox(T("Áudio de alta qualidade"), &hq);
    g.spu_hq = hq;
    const char *bm[] = {T("Original"), T("Remix de Tonica \u2605GF\u2605")};
    ImGui::Combo(T("Música de batalha"), &g.battle_remix, bm, 2);
    ImGui::PopItemWidth();
    ImGui::PushTextWrapPos(0);
    ImGui::TextDisabled("%s", T("Combates comuns. Remix: \"Shin Megami Tensei I - Battle Theme [Remix]\", de Tonica \u2605GF\u2605 "
                                "(youtu.be/rZcbfJxa5Us)."));
    ImGui::PopTextWrapPos();
}
static void cheat_box(const char *label, int *v, const char *tip) {
    bool b = *v;
    ImGui::Checkbox(T(label), &b);
    *v = b;
    ImGui::SetItemTooltip("%s", T(tip));
}
static void tab_cheats() {  // T073 (kongo_cheats.c)
    cheat_box("Travar alinhamento", &g.cheat_align,
              "Os pontos de alinhamento ganhos não mudam o alinhamento atual (Law / Neutral / Chaos).");
    cheat_box("Dinheiro 999.999", &g.cheat_macca,
              "O dinheiro vira 999.999 ao começar ou carregar um jogo; gastar funciona normalmente.");
    cheat_box("Magnetita 9.999 (travada)", &g.cheat_mag, "A magnetita fica sempre em 9.999: não aumenta nem diminui.");
    cheat_box("5 pontos de atributo por nível", &g.cheat_points,
              "Cada nível do personagem principal dá 5 pontos para distribuir nos atributos, em vez de 1.");
    cheat_box("Drops de inimigos garantidos", &g.cheat_drops,
              "Todo inimigo que tem um item sempre o deixa ao morrer, e a Magic Stone / Jewel também sai sempre.");
    cheat_box("Fiends garantidos", &g.cheat_fiends,
              "Os inimigos fixos que podem virar um fiend (David, Pale Rider ou Daisoujou, nível 99) sempre viram, em vez de 1 vez em 256.");
    ImGui::PushItemWidth(380 * g_scale);
    const char *xp[8] = {T("Normal (1x)"), "3x", "5x", "10x", "16x", "99x", "255x", "9999x"};
    ImGui::Combo(T("XP ganho em batalhas"), &g.cheat_xp, xp, 8);
    ImGui::PopItemWidth();
    ImGui::TextDisabled("%s", T("Valem a partir da próxima vez que o jogo for aberto."));
}
static void tab_install() {
    ImGui::PushTextWrapPos(0);
    ImGui::TextDisabled("%s", T("Use o .cue/.bin do seu próprio disco de Shin Megami Tensei (Japão, SLPS-03170). O patch de tradução inglesa "
                               "(ShinMegamiTenseiPS1_English_v1.1.xdelta) é procurado junto do disco ou numa pasta 'translation' ao lado dele."));
    ImGui::PopTextWrapPos();
    static char buf[1024];
    static bool init;
    if (!init) { snprintf(buf, sizeof buf, "%s", g.disc.c_str()); init = true; }
    ImGui::SetNextItemWidth(-150 * g_scale);
    if (ImGui::InputText("##disc", buf, sizeof buf)) g.disc = buf;
    ImGui::SameLine();
    if (ImGui::Button(T("Escolher..."), ImVec2(-1, 0))) {
        static const SDL_DialogFileFilter flt[] = {{"PS1 disc (.cue, .bin)", "cue;bin"}};
        SDL_ShowOpenFileDialog([](void *, const char *const *files, int) {
            if (files && files[0]) { snprintf(buf, sizeof buf, "%s", files[0]); g.disc = buf; save(); }
        }, NULL, SDL_GetKeyboardFocus(), flt, 1, NULL, false);
    }
    ImGui::Spacing();
    {  // what the install makes (install_run.ps1 -NoTextures when unticked)
        bool it = g.inst_tex;
        ImGui::BeginDisabled(g_istate == 1);
        if (ImGui::Checkbox(T("Baixar as texturas em 4K"), &it)) { g.inst_tex = it; save(); refresh_checks(); }
        ImGui::EndDisabled();
        ImGui::PushTextWrapPos(0);
        ImGui::TextDisabled("%s", T(g.inst_tex ? "Baixa mais uns 2 GB e precisa de uns 10 GB livres."
                                               : "Instala só o jogo, com as texturas originais: mais rápido e uns 4 GB livres. "
                                                 "Dá para baixar as texturas depois, marcando a opção e clicando em Reparar / atualizar."));
        ImGui::PopTextWrapPos();
    }
    ImGui::Spacing();
    ImGui::Text("%s", T("O que este PC tem"));
    if (ImGui::BeginTable("chk", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV)) {
        ImGui::TableSetupColumn("a", ImGuiTableColumnFlags_WidthStretch, 0.45f);
        ImGui::TableSetupColumn("b", ImGuiTableColumnFlags_WidthStretch, 0.55f);
        ImGui::TableNextRow(); ImGui::TableNextColumn(); ImGui::Text("%s", T("Placa de vídeo"));
        ImGui::TableNextColumn(); ImGui::Text("%s", g_gpu.empty() ? "?" : g_gpu.c_str());
        for (auto &c : g_checks) {
            ImGui::TableNextRow(); ImGui::TableNextColumn(); ImGui::Text("%s", T(c.what));
            ImGui::TableNextColumn();
            if (c.ok) ImGui::TextColored(ImVec4(0.4f, 0.9f, 0.5f, 1), "%s", T("ok"));
            else ImGui::TextColored(ImVec4(1, 0.75f, 0.3f, 1), "%s", T(c.missing));
        }
        ImGui::EndTable();
    }
    ImGui::Spacing();
    int st = g_istate;
    if (st == 1) {
        std::string step;
        { std::lock_guard<std::mutex> l(g_ilock); step = g_istep; }
        int idx = 0;
        for (int i = 0; i < k_nsteps; i++) if (step == k_steps[i]) idx = i;
        char lbl[256];
        snprintf(lbl, sizeof lbl, "%s %s", T("Instalando..."), T(k_steps_ui[idx]));
        ImGui::ProgressBar((idx + 0.5f) / k_nsteps, ImVec2(-150 * g_scale, 0), lbl);
        ImGui::SameLine();
        if (ImGui::Button(T("Cancelar"), ImVec2(-1, 0))) install_cancel();
    } else {
        bool installed = !game_exe().empty();
        ImGui::BeginDisabled(g.disc.empty());
        if (ImGui::Button(installed ? T("Reparar / atualizar") : T("Instalar"), ImVec2(240 * g_scale, 0))) { save(); install_start(); }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button(T("Ver log"))) ShellExecuteA(NULL, "open", path("build\\install.log").c_str(), NULL, NULL, SW_SHOWNORMAL);
        if (st == 2) ImGui::TextColored(ImVec4(0.4f, 0.9f, 0.5f, 1), "%s", T("Instalação concluída."));
        if (st == 3) {
            std::lock_guard<std::mutex> l(g_ilock);
            ImGui::PushTextWrapPos(0);
            ImGui::TextColored(ImVec4(1, 0.4f, 0.4f, 1), "%s%s", T("A instalação falhou: "), g_ifail.c_str());
            ImGui::PopTextWrapPos();
        }
    }
    ImGui::BeginChild("log", ImVec2(0, 0), ImGuiChildFlags_Borders);
    {
        std::lock_guard<std::mutex> l(g_ilock);
        for (auto &s : g_ilog) ImGui::TextUnformatted(s.c_str());
        if (st == 1) ImGui::SetScrollHereY(1.0f);
    }
    ImGui::EndChild();
}

// ---------------------------------------------------------------- main
int main(int argc, char **argv) {
    const char *base = SDL_GetBasePath();
    g_root = base ? base : ".";
    while (!g_root.empty() && (g_root.back() == '/' || g_root.back() == '\\')) g_root.pop_back();
    // --shot <file.bmp> [tab]: render a few frames of that tab, save the window as a BMP and quit (tests)
    const char *shot = argc > 2 && !strcmp(argv[1], "--shot") ? argv[2] : NULL;
    int shot_tab = argc > 3 ? atoi(argv[3]) : 0, frame_no = 0;
    // --play: what the Play button does (writes settings.toml from kongo.ini, starts the game) without the window (tests)
    if (argc > 1 && !strcmp(argv[1], "--play")) {
        load();
        detect_gpu();
        return launch() ? 0 : 1;
    }
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD) && !SDL_Init(SDL_INIT_VIDEO)) {
        MessageBoxA(NULL, SDL_GetError(), "Kongo", MB_ICONERROR);
        return 1;
    }
    SDL_Window *win = SDL_CreateWindow("Kongo - Shin Megami Tensei", 980, 700, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIDDEN);
    SDL_Renderer *ren = win ? SDL_CreateRenderer(win, NULL) : NULL;
    if (win && !ren) ren = SDL_CreateRenderer(win, "software");  // (old or missing graphics driver)
    if (!ren) { MessageBoxA(NULL, "Could not create the launcher window.", "Kongo", MB_ICONERROR); return 1; }
    SDL_SetRenderVSync(ren, 1);
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = NULL;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad | ImGuiConfigFlags_NavEnableKeyboard;
    float scale = SDL_GetWindowDisplayScale(win);
    g_scale = scale > 0 ? scale : 1;
    SDL_SetWindowSize(win, (int)(980 * g_scale), (int)(700 * g_scale));
    SDL_SetWindowPosition(win, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
    if (!shot) SDL_ShowWindow(win);
    static const ImWchar ranges[] = {0x0020, 0x00FF, 0x2000, 0x206F, 0x25A0, 0x25FF, 0x2600, 0x26FF, 0x2700, 0x27BF, 0};
    ImFontConfig fc;
    if (!io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\segoeui.ttf", 17.0f * g_scale, &fc, ranges)) io.Fonts->AddFontDefault();
    fc.MergeMode = true;  // (○ ✕ for the confirm-button choice)
    io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\seguisym.ttf", 17.0f * g_scale, &fc, ranges);
    ImGui::StyleColorsDark();
    ImGuiStyle &st = ImGui::GetStyle();
    st.WindowRounding = 0; st.FrameRounding = 4; st.FramePadding = ImVec2(8, 5); st.ItemSpacing = ImVec2(10, 8);
    st.ScaleAllSizes(g_scale);
    st.Colors[ImGuiCol_Button] = ImVec4(0.45f, 0.12f, 0.14f, 1);
    st.Colors[ImGuiCol_ButtonHovered] = ImVec4(0.62f, 0.18f, 0.2f, 1);
    st.Colors[ImGuiCol_Tab] = ImVec4(0.3f, 0.1f, 0.12f, 1);
    st.Colors[ImGuiCol_TabSelected] = ImVec4(0.55f, 0.16f, 0.18f, 1);
    st.Colors[ImGuiCol_TabHovered] = ImVec4(0.62f, 0.18f, 0.2f, 1);
    ImGui_ImplSDL3_InitForSDLRenderer(win, ren);
    ImGui_ImplSDLRenderer3_Init(ren);
    bool first_run = !exists(path("kongo.ini"));
    load();
    if (first_run) {  // the Windows language for the launcher
        int nloc = 0;
        SDL_Locale **loc = SDL_GetPreferredLocales(&nloc);
        if (loc && nloc > 0 && loc[0]->language) g_lang = g.lang = !strcmp(loc[0]->language, "pt") ? 0 : !strcmp(loc[0]->language, "es") ? 2 : 1;
        SDL_free(loc);
    }
    detect_gpu();
    if (tech_in_use() < 0) g.dlss = 0;
    refresh_checks();
    bool run = true, start_on_install = game_exe().empty();
    int last_state = 0;
    Uint64 last_check = SDL_GetTicks();
    while (run) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            ImGui_ImplSDL3_ProcessEvent(&e);
            if (e.type == SDL_EVENT_QUIT) run = false;
            if (e.type == SDL_EVENT_GAMEPAD_ADDED) SDL_OpenGamepad(e.gdevice.which);
        }
        if (g_istate != last_state || SDL_GetTicks() - last_check > 3000) {  // (the checklist follows the install)
            last_state = g_istate;
            last_check = SDL_GetTicks();
            refresh_checks();
        }
        ImGui_ImplSDLRenderer3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();
        const ImGuiViewport *vp = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(vp->WorkPos);
        ImGui::SetNextWindowSize(vp->WorkSize);
        ImGui::Begin("main", NULL, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
        ImGui::SetWindowFontScale(1.5f);
        ImGui::TextColored(ImVec4(0.95f, 0.45f, 0.4f, 1), "Shin Megami Tensei");
        ImGui::SetWindowFontScale(1.0f);
        ImGui::TextDisabled("Kongo · %s", T("Recompilação nativa para PC · configuração"));
        {
            static const char *ll[] = {"Português (Brasil)", "English", "Español"};
            ImGui::SameLine(ImGui::GetContentRegionMax().x - 370 * g_scale);
            ImGui::SetNextItemWidth(170 * g_scale);
            ImGui::Combo(T("Idioma do launcher"), &g.lang, ll, 3);
            g_lang = g.lang;
        }
        bool have_exe = !game_exe().empty();
        float bottom = ImGui::GetFrameHeightWithSpacing() * 3.9f;
        ImGui::BeginChild("tabs", ImVec2(0, -bottom));
        if (ImGui::BeginTabBar("t")) {
            auto sel = [&](int i) -> ImGuiTabItemFlags {
                if (shot) return shot_tab == i ? ImGuiTabItemFlags_SetSelected : 0;
                return start_on_install && i == 4 ? ImGuiTabItemFlags_SetSelected : 0;
            };
            if (ImGui::BeginTabItem(T("Gráficos"), NULL, sel(0))) { tab_graphics(); ImGui::EndTabItem(); }
            if (ImGui::BeginTabItem(T("Controles"), NULL, sel(1))) { tab_controls(); ImGui::EndTabItem(); }
            if (ImGui::BeginTabItem(T("Áudio"), NULL, sel(2))) { tab_audio(); ImGui::EndTabItem(); }
            if (ImGui::BeginTabItem(T("Cheats"), NULL, sel(3))) { tab_cheats(); ImGui::EndTabItem(); }
            if (ImGui::BeginTabItem(T("Instalação"), NULL, sel(4))) { tab_install(); ImGui::EndTabItem(); }
            start_on_install = false;
            ImGui::EndTabBar();
        }
        ImGui::EndChild();
        ImGui::Separator();
        ImGui::PushTextWrapPos(0);
        ImGui::TextDisabled("%s", T("Não inclui arquivos do jogo: use somente a sua própria cópia. Projeto de fãs gratuito, sem relação com Atlus, "
                                    "SEGA ou Sony. Tradução inglesa: Tom, Fothsid e FlashPV. Remix da música de batalha: Tonica \u2605GF\u2605. Base: PSXRecomp (PolyForm Noncommercial)."));
        ImGui::PopTextWrapPos();
        if (!have_exe) ImGui::TextColored(ImVec4(1, 0.5f, 0.4f, 1), "%s", T("O jogo ainda não está instalado: abra a aba Instalação."));
        else ImGui::TextDisabled("%s", g_status.empty() ? T("Pronto. Ajustes em kongo.ini") : g_status.c_str());
        ImGui::BeginDisabled(!have_exe || g_istate == 1);
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.15f, 0.55f, 0.3f, 1));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.2f, 0.7f, 0.4f, 1));
        if (ImGui::Button(T("JOGAR"), ImVec2(200 * g_scale, 0)) && launch()) run = false;
        ImGui::PopStyleColor(2);
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button(T("Salvar ajustes"))) g_status = save() ? T("Ajustes salvos.") : T("Não foi possível gravar kongo.ini");
        ImGui::SameLine();
        if (ImGui::Button(T("Sair"))) run = false;
        ImGui::End();
        ImGui::Render();
        SDL_SetRenderDrawColor(ren, 20, 14, 16, 255);
        SDL_RenderClear(ren);
        ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), ren);
        if (shot && ++frame_no == 5) {
            SDL_Surface *sf = SDL_RenderReadPixels(ren, NULL);
            if (sf) { SDL_SaveBMP(sf, shot); SDL_DestroySurface(sf); }
            run = false;
        }
        SDL_RenderPresent(ren);
    }
    if (g_istate == 1) install_cancel();  // (closing the launcher stops an install; re-running resumes it)
    if (!shot) save();
    ImGui_ImplSDLRenderer3_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
