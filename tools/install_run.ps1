# Kongo install, run by the launcher's "Instalação" tab in the background. Its output goes to build\install.log;
# "@@STEP id" lines drive the launcher's checklist, "@@FAIL reason" explains a failure, "@@DONE" ends it.
# By hand:  powershell -ExecutionPolicy Bypass -File tools\install_run.ps1 -Disc "D:\SMT\Shin Megami Tensei (Japan).cue"
# Every download comes from tools\deps.json (pinned). Re-running is safe: whatever is already there is detected and
# skipped. The user's own files are never modified (Constitution art. II.1).
param([Parameter(Mandatory = $true)][string]$Disc, [string]$Patch = '', [switch]$NoTextures)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
# any error nobody expected still reaches the launcher as a reason (@@FAIL), not just a bare exit code
trap { Write-Output "@@FAIL Erro inesperado: $($_.Exception.Message)"; exit 1 }
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root
. "$PSScriptRoot\install_common.ps1"
$deps = Get-Content -Raw -Encoding UTF8 "$root\tools\deps.json" | ConvertFrom-Json
$profile = Get-Content -Raw -Encoding UTF8 "$root\games\smt1\profile.json" | ConvertFrom-Json
New-Item -ItemType Directory -Force "$root\build" | Out-Null
function Fail([string]$why) { Write-Output "@@FAIL $why"; exit 1 }
function Run([string]$exe, [string[]]$a) {
    # Windows PowerShell 5.1 turns a program's stderr lines (git's "Cloning into...", cmake/ninja progress) into
    # errors under 'Stop' and would end the install mid-step: here only the exit code decides
    $ErrorActionPreference = 'Continue'
    Write-Output "> $exe $($a -join ' ')"
    & $exe @a 2>&1 | ForEach-Object { "$_" }
    if ($LASTEXITCODE -ne 0) { Fail "$([IO.Path]::GetFileName($exe)) terminou com erro $LASTEXITCODE" }
}
function Download([string]$url, [string]$out) {
    Write-Output "download: $url"
    Invoke-WebRequest -Uri $url -OutFile $out -UseBasicParsing
    Add-Content "$root\build\download_hashes.txt" "$((Get-FileHash -Algorithm SHA256 $out).Hash.ToLower())  $url"
}

# ---- 0. the disc first: nothing is downloaded for a wrong disc (art. II.3)
Write-Output '@@STEP disc'
$bin = Resolve-DiscBin $Disc
if (-not $bin) { Fail "Não achei o arquivo .bin do disco a partir de '$Disc'." }
Write-Output "disco: $bin"
$sha = (Get-FileHash -Algorithm SHA1 $bin).Hash.ToLower()
if ($sha -ne $profile.disc.bin_sha1) {
    Fail "Este não é o disco esperado (Shin Megami Tensei, Japão, SLPS-03170). SHA-1 $sha; esperado $($profile.disc.bin_sha1)."
}
if (-not $Patch) { $Patch = Find-TranslationPatch (Split-Path -Parent $bin) }
if (-not $Patch) { Fail "Não achei o patch de tradução inglesa ($($profile.translation.file)) junto do disco nem na pasta 'translation'." }
$psha = (Get-FileHash -Algorithm SHA1 $Patch).Hash.ToLower()
if ($psha -ne $profile.translation.patch_sha1) { Fail "O patch '$Patch' não é a tradução inglesa v1.1 esperada (SHA-1 $psha)." }
Write-Output "ok: disco e patch conferem"
# space: PSXRecomp + toolchain (~2 GB), the program (~1 GB), 4K textures (~3 GB) plus their work files while they are made
# (-NoTextures, the launcher's "Gerar as texturas em 4K" unticked: the program only, with the game's own textures)
$needGB = if ($NoTextures -or (Test-Path "$root\textures\SLPS-03170\replacements")) { 4 } else { 20 }
$freeGB = Get-FreeGB $root
if ($freeGB -lt $needGB) { Fail "Pouco espaço livre no disco da pasta do Kongo: $freeGB GB; a instalação precisa de uns $needGB GB." }
Write-Output "ok: $freeGB GB livres"
# the AI upscaler (Real-ESRGAN) runs on Vulkan; without it the textures step would fail after the long build
if (-not $NoTextures -and -not (Test-Vulkan)) {
    Fail 'A placa de vídeo não tem Vulkan (vulkan-1.dll ausente): atualize o driver da placa de vídeo e rode a instalação de novo.'
}

# ---- 1. tools the installer itself needs (Python, Git)
Write-Output '@@STEP tools'
foreach ($w in $deps.winget) {
    if (Test-Tool $w.check) { Write-Output "ok: $($w.id)"; continue }
    Install-Tool $w
    if (-not (Test-Tool $w.check)) {
        if ($w.check -eq 'python') { Fail 'Python 3.11 ou mais novo não encontrado (um Python mais antigo não serve). Reinicie o Windows e rode a instalação de novo.' }
        Fail "$($w.id) foi instalado mas não foi encontrado; reinicie o Windows e rode a instalação de novo."
    }
}
$python = $null
foreach ($l in @(Get-PythonExe -Log)) { if ("$l" -like 'pulado:*') { Write-Output $l } else { $python = "$l" } }
if (-not $python -or -not (Test-Path -LiteralPath $python)) { Fail 'Python 3.11 ou mais novo não encontrado (um Python mais antigo não serve). Reinicie o Windows e rode a instalação de novo.' }
Write-Output "python: $python"
# first on PATH for the rest of the install: the recompile's own scripts call "python" by name, and a broken or old
# Python earlier on PATH would be the one they get
$pyDir = Split-Path -Parent $python
$env:PATH = "$pyDir;$pyDir\Scripts;$env:PATH"

# ---- 2. English translation applied to a copy of the disc (requirement: text JP -> EN during install)
Write-Output '@@STEP translation'
$enBin = "$root\disc\smt1_en.bin"
New-Item -ItemType Directory -Force "$root\disc" | Out-Null
$have = (Test-Path $enBin) -and ((Get-FileHash -Algorithm SHA1 $enBin).Hash.ToLower() -eq $profile.translation.patched_bin_sha1)
if (-not $have) {
    Run $python @('-I', "$root\tools\disc\xdelta.py", $bin, $Patch, $enBin)
    $osha = (Get-FileHash -Algorithm SHA1 $enBin).Hash.ToLower()
    if ($osha -ne $profile.translation.patched_bin_sha1) { Fail "O disco traduzido saiu diferente do esperado (SHA-1 $osha)." }
}
"FILE `"smt1_en.bin`" BINARY`r`n  TRACK 01 MODE2/2352`r`n    INDEX 01 00:00:00`r`n" | Set-Content -NoNewline -Encoding ASCII "$root\disc\smt1_en.cue"
Write-Output 'ok: disco em inglês pronto (disc\smt1_en.bin)'

# ---- 3. PSXRecomp at its pinned commit + its toolchain (clang, CMake, Ninja)
Write-Output '@@STEP framework'
foreach ($g in $deps.git) {
    $dir = "$root\$($g.dir)"
    if (-not (Test-Path "$dir\.git")) { Run 'git' @('-c', 'core.longpaths=true', 'clone', $g.url, $dir) }
    $head = (& git -C $dir rev-parse HEAD).Trim()
    if ($head -ne $g.commit) {
        Run 'git' @('-C', $dir, 'fetch', 'origin', $g.commit)
        Run 'git' @('-C', $dir, 'checkout', '-q', $g.commit)
    }
    Run 'git' @('-C', $dir, '-c', 'core.longpaths=true', 'submodule', 'update', '--init', '--recursive')
}
Run $python @("$root\third_party\psxrecomp\psxrecomp_cli.py", 'ensure-toolchain')
Add-ToolchainPath
# Kongo's marked fixes to PSXRecomp (docs/UPSTREAM.md): idempotent, they stop the install if an anchor moved
Run $python @('-I', "$root\tools\upstream\patch_test_registration.py", "$root\third_party\psxrecomp")
Run $python @('-I', "$root\tools\upstream\patch_hd_texture_budget.py", "$root\third_party\psxrecomp")
Run $python @('-I', "$root\tools\upstream\patch_d3d12_present.py", "$root\third_party\psxrecomp")
Run $python @('-I', "$root\tools\upstream\patch_fmv_hd_4k.py", "$root\third_party\psxrecomp")
Run $python @('-I', "$root\tools\upstream\patch_d3d12_renderer.py", "$root\third_party\psxrecomp")
Run $python @('-I', "$root\tools\upstream\patch_d3d12_hd_textures.py", "$root\third_party\psxrecomp")
Run $python @('-I', "$root\tools\upstream\patch_d3d12_fmv_hd.py", "$root\third_party\psxrecomp")
Run $python @('-I', "$root\tools\upstream\patch_d3d12_scale.py", "$root\third_party\psxrecomp")
Run $python @('-I', "$root\tools\upstream\patch_msvc_abi.py", "$root\third_party\psxrecomp")
Run $python @('-I', "$root\tools\upstream\patch_hd_savestate_texupload.py", "$root\third_party\psxrecomp")
Run $python @('-I', "$root\tools\upstream\patch_uwp_desktop_apis.py", "$root\third_party\psxrecomp")
Run $python @('-I', "$root\tools\upstream\patch_uwp_file_anchors.py", "$root\third_party\psxrecomp")
Run $python @('-I', "$root\tools\upstream\patch_uwp_perf.py", "$root\third_party\psxrecomp")
# fmt 9.1 (bundled by PSXRecomp) rejects its own format strings as consteval under clang 22: [KONGO] T011
$env:CXXFLAGS = '-DFMT_CONSTEVAL='

# ---- 4. recompile the game from the English disc and build the program
Write-Output '@@STEP recompile'
$proj = "$root\port\Kongo"
# the title project expects the framework at port\Kongo\psxrecomp: a junction to the pinned clone
if (-not (Test-Path "$proj\psxrecomp")) { New-Item -ItemType Junction -Path "$proj\psxrecomp" -Target "$root\third_party\psxrecomp" | Out-Null }
$bash = Get-BashExe
if (-not $bash) { Fail 'bash.exe (do Git for Windows) não encontrado.' }
Push-Location $proj
Run $bash @('psxrecomp/tools/ci/build_emitters.sh')
Pop-Location
Run $python @("$root\third_party\psxrecomp\psxrecomp_cli.py", 'generate', '--config', "$proj\game.toml", '--project-root', $proj, '--disc', "$root\disc\smt1_en.cue")
Write-Output '@@STEP build'
Run $python @("$root\third_party\psxrecomp\psxrecomp_cli.py", 'rebuild', '--config', "$proj\game.toml", '--project-root', $proj, '--build-dir', "$proj\build-release", '--no-pgo')

# ---- 5. AI upscaler (textures are upscaled to 4K from the game's own images on this PC: tools\textures)
Write-Output '@@STEP upscaler'
foreach ($f in $deps.files | Where-Object { -not $_.when }) {
    $dst = "$root\$($f.unzip)"
    # without textures only FFmpeg is needed (the battle music remix); the AI tools (Real-ESRGAN, RIFE) are skipped
    if ($NoTextures -and $f.unzip -ne 'third_party/ffmpeg') { Write-Output "pulado: $($f.name) (instalação sem texturas 4K)"; continue }
    if (Test-Path $dst) { Write-Output "ok: $($f.name)"; continue }
    $zip = "$root\build\dl_" + [IO.Path]::GetFileName($f.url)
    Download $f.url $zip
    if ($f.sha256 -and (Get-FileHash $zip -Algorithm SHA256).Hash -ne $f.sha256) {
        Remove-Item $zip; Fail "$($f.name): o arquivo baixado não confere (SHA-256 diferente do esperado)."
    }
    Expand-Archive -Path $zip -DestinationPath $dst -Force
    Remove-Item $zip
}
# ESRGAN models for demons and characters (T081): downloaded from their authors' links, checked, converted to ncnn
if (-not $NoTextures) {
    foreach ($m in $deps.models) {
        $out = "$root\third_party\realesrgan\models"
        if ((Test-Path "$out\$($m.file).bin") -and (Test-Path "$out\$($m.file).param")) { Write-Output "ok: $($m.name)"; continue }
        $pth = "$root\build\dl_$($m.file).pth"
        Download $m.url $pth
        if ((Get-FileHash $pth -Algorithm SHA256).Hash -ne $m.sha256) {
            Remove-Item $pth; Fail "$($m.name): o arquivo baixado não confere (SHA-256 diferente do esperado)."
        }
        Run $python @('-I', "$root\tools\textures\esrgan_ncnn.py", $pth, $out, $m.file)
        Remove-Item $pth
    }
}
if (-not $NoTextures -and (Test-Path "$root\tools\textures\make_pack.py")) {
    Write-Output '@@STEP textures'
    Run $python @('-I', "$root\tools\textures\make_pack.py", $root)
}
# battle music remix (T071): music\battle_remix.mp3 -> build-release\music\battle_remix.kbgm (skipped without it)
Run $python @('-I', "$root\tools\music\make_music.py", $root)

# ---- 6. DLSS (only on NVIDIA RTX): the user's local SDK first (C:\DLSS), else NVIDIA's download
Write-Output '@@STEP dlss'
foreach ($f in $deps.files | Where-Object { $_.when -eq 'rtx' }) {
    if (-not (Test-RtxGpu)) { Write-Output "pulado: $($f.name) (sem placa NVIDIA RTX)"; continue }
    $src = $null
    if ($f.local -and (Test-Path "$($f.local)\$($f.copy.from)\nvngx_dlss.dll")) { $src = "$($f.local)\$($f.copy.from)" }
    else {
        $dst = "$root\$($f.unzip)"
        if (-not (Test-Path $dst)) {
            $zip = "$root\build\dl_" + [IO.Path]::GetFileName($f.url)
            Download $f.url $zip
            Expand-Archive -Path $zip -DestinationPath $dst -Force
            Remove-Item $zip
        }
        $src = (Get-ChildItem $dst -Filter 'nvngx_dlss.dll' -Recurse | Where-Object { $_.DirectoryName -like '*bin\x64' } | Select-Object -First 1).DirectoryName
    }
    if (-not $src) { Fail "$($f.name): nvngx_dlss.dll não encontrado" }
    $to = "$root\$($f.copy.to)"
    New-Item -ItemType Directory -Force $to | Out-Null
    foreach ($n in $f.copy.files) { Copy-Item "$src\$n" "$to\" -Force }
    Write-Output "ok: DLSS copiado de $src"
}

# ---- 7. AMD FSR (any DirectX 12 GPU, T072): the signed FidelityFX DLLs, from the user's local SDK
#         (C:\FidelityFX-SDK-2.4.0) or AMD's repository at the v2.4.0 tag, each checked by its SHA-256
Write-Output '@@STEP fsr'
foreach ($f in $deps.files | Where-Object { $_.when -eq 'fsr' }) {
    $to = "$root\$($f.copy.to)"
    New-Item -ItemType Directory -Force $to | Out-Null
    foreach ($n in $f.copy.files) {
        $dst = "$to\$($n.name)"
        if ((Test-Path $dst) -and (Get-FileHash $dst -Algorithm SHA256).Hash -eq $n.sha256) { continue }
        $local = "$($f.local)\$($f.copy.from)\$($n.name)"
        if ($f.local -and (Test-Path $local) -and (Get-FileHash $local -Algorithm SHA256).Hash -eq $n.sha256) {
            Copy-Item $local $dst -Force
        } else {
            Download "$($f.url)/$($n.name)" $dst
            if ((Get-FileHash $dst -Algorithm SHA256).Hash -ne $n.sha256) {
                Remove-Item $dst; Fail "$($n.name): o arquivo baixado não confere (SHA-256 diferente do esperado)."
            }
        }
    }
    Write-Output "ok: $($f.name)"
}
Write-Output '@@DONE'
