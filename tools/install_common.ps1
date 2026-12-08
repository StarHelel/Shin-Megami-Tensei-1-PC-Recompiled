# Shared by the install run and the launcher's checks: what this PC has and is missing (tools\deps.json).
function Refresh-Path {
    $env:PATH = [Environment]::GetEnvironmentVariable('PATH', 'Machine') + ';' + [Environment]::GetEnvironmentVariable('PATH', 'User')
}
function Test-PythonOk([string]$exe) {
    # PSXRecomp's psxrecomp_cli.py needs Python 3.11 or newer; an older Python on PATH must not be picked
    & $exe -c 'import sys; sys.exit(0 if sys.version_info >= (3, 11) else 1)' 2>$null | Out-Null
    return $LASTEXITCODE -eq 0
}
function Get-PythonExe {
    $cands = @()
    foreach ($c in @('python', 'py')) {
        $g = Get-Command $c -ErrorAction SilentlyContinue
        # (the Microsoft Store "python" alias only opens the Store: skip WindowsApps stubs)
        if ($g -and $g.Source -notlike '*WindowsApps*') { $cands += $g.Source }
    }
    $cands += @(Get-ChildItem "$env:LOCALAPPDATA\Programs\Python" -Filter python.exe -Recurse -ErrorAction SilentlyContinue |
        Sort-Object FullName -Descending | ForEach-Object { $_.FullName })
    foreach ($c in $cands) { if (Test-PythonOk $c) { return $c } }
    return $null
}
function Get-BashExe {
    $g = Get-Command git -ErrorAction SilentlyContinue
    if ($g) {
        $b = Join-Path (Split-Path -Parent (Split-Path -Parent $g.Source)) 'bin\bash.exe'
        if (Test-Path $b) { return $b }
        $b = Join-Path (Split-Path -Parent (Split-Path -Parent $g.Source)) 'usr\bin\bash.exe'
        if (Test-Path $b) { return $b }
    }
    foreach ($b in @("$env:ProgramFiles\Git\bin\bash.exe", 'C:\msys64\usr\bin\bash.exe')) { if (Test-Path $b) { return $b } }
    return $null
}
function Test-Tool([string]$check) {
    switch ($check) {
        'python' { return [bool](Get-PythonExe) }
        'git' { return [bool](Get-Command git -ErrorAction SilentlyContinue) -and [bool](Get-BashExe) }
        default { return [bool](Get-Command $check -ErrorAction SilentlyContinue) }
    }
}
# winget first; without winget (old Windows 10, LTSC) the pinned official installer from deps.json, silently
function Install-Tool($w) {
    $ErrorActionPreference = 'Continue'  # (winget's stderr is progress, not failure: see Run in install_run.ps1)
    if (Get-Command winget -ErrorAction SilentlyContinue) {
        $a = @('install', '--id', $w.id, '-e', '--accept-package-agreements', '--accept-source-agreements', '--silent', '--scope', 'user')
        Write-Output "> winget $($a -join ' ')"
        & winget @a 2>&1 | ForEach-Object { "$_" }
        Refresh-Path
        if (Test-Tool $w.check) { return }
    }
    if (-not $w.fallback) { return }
    $exe = "$root\build\dl_" + [IO.Path]::GetFileName($w.fallback.url)
    Download $w.fallback.url $exe
    Write-Output "> $exe $($w.fallback.args)"
    Start-Process -FilePath $exe -ArgumentList $w.fallback.args -Wait
    Remove-Item $exe -ErrorAction SilentlyContinue
    Refresh-Path
}
function Get-ToolchainDir {
    $base = "$env:USERPROFILE\.local\share\retcomm\toolchains\cmake-clang-v1"
    $d = Get-ChildItem $base -Directory -ErrorAction SilentlyContinue | Where-Object { Test-Path "$($_.FullName)\bin\clang.exe" } |
        Sort-Object Name -Descending | Select-Object -First 1
    if ($d) { return $d.FullName }
    return $null
}
function Add-ToolchainPath {
    $t = Get-ToolchainDir
    if ($t) { $env:PSXRECOMP_TOOLCHAIN_DIR = $t; $env:PATH = "$t\bin;$env:PATH" }
}
# A .cue (its FILE line, or the only .bin next to it) or a .bin directly
function Resolve-DiscBin([string]$p) {
    if (-not (Test-Path -LiteralPath $p)) { return $null }
    if ($p -match '\.bin$') { return (Resolve-Path -LiteralPath $p).Path }
    $dir = Split-Path -Parent (Resolve-Path -LiteralPath $p).Path
    if ($p -match '\.cue$') {
        foreach ($l in Get-Content -LiteralPath $p) {
            if ($l -match 'FILE\s+"(.+)"') { $b = Join-Path $dir $Matches[1]; if (Test-Path -LiteralPath $b) { return $b } }
        }
    }
    $bins = @(Get-ChildItem -LiteralPath $dir -Filter '*.bin')
    if ($bins.Count -eq 1) { return $bins[0].FullName }
    return $null
}
# The English patch next to the disc, in a "translation" folder beside it, or in Kongo's own translations\
function Find-TranslationPatch([string]$discDir) {
    foreach ($d in @($discDir, "$discDir\translation", "$discDir\translations", "$root\translations")) {
        $f = Get-ChildItem -LiteralPath $d -Filter '*.xdelta' -ErrorAction SilentlyContinue |
            Where-Object { (Get-FileHash -Algorithm SHA1 $_.FullName).Hash.ToLower() -eq $profile.translation.patch_sha1 } | Select-Object -First 1
        if ($f) { return $f.FullName }
    }
    return $null
}
# Real-ESRGAN (texture upscaling) runs on Vulkan: the GPU driver installs vulkan-1.dll
function Test-Vulkan { return Test-Path "$env:SystemRoot\System32\vulkan-1.dll" }
function Get-FreeGB([string]$dir) {
    $d = (Get-Item -LiteralPath $dir).PSDrive
    return [math]::Floor($d.Free / 1GB)
}
function Test-RtxGpu {
    $gpus = Get-CimInstance Win32_VideoController -ErrorAction SilentlyContinue
    return [bool]($gpus | Where-Object { $_.Name -match 'NVIDIA' -and $_.Name -match 'RTX' })
}
