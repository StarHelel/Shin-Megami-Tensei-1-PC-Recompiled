# Dev test: start the recompiled game, play a scripted key sequence, take window captures and frame bursts, then
# close the game (user rule: always close the game after testing). Bursts are checked by shake_detect.py.
#   powershell -ExecutionPolicy Bypass -File tools\dev\play_script.ps1 -Script "w40 kENTER w5 s b12 kX*3 w2 s"
# Steps: wN = wait N seconds (decimals ok) · kKEY[*n] = tap a key (n times) · hKEY:ms = hold a key · dKEY / uKEY = key down / up · s = window shot
#        cNAME = copy the RAM dump (needs KONGO_RAM_DUMP) to <out>\NAME.bin
#        m = loop mark · jMAP:N = go back to the mark (at most N times) while the city map is on screen (light centre;
#        a random battle ends the loop, encounters come at varying times)
#        bN = burst of N consecutive captures (shake detector) · Keys: ENTER X S Z A UP DOWN LEFT RIGHT RSHIFT Q W E R
param([Parameter(Mandatory = $true)][string]$Script, [string]$Out = 'build\shots', [string]$Exe = '', [string[]]$GameArgs = @())
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
if (-not $Exe) { $Exe = "$root\port\Kongo\build-release\Kongo.exe" }
$outDir = "$root\$Out"
if (Test-Path $outDir) { Remove-Item "$outDir\*.png", "$outDir\*.bin" -ErrorAction SilentlyContinue }
New-Item -ItemType Directory -Force $outDir | Out-Null
Add-Type -AssemblyName System.Drawing
Add-Type @'
using System; using System.Runtime.InteropServices;
public static class W {
  [StructLayout(LayoutKind.Sequential)] public struct R { public int L, T, Ri, B; }
  [StructLayout(LayoutKind.Sequential)] public struct KI { public ushort vk, scan; public uint flags, time; public IntPtr extra; }
  [StructLayout(LayoutKind.Sequential, Size = 40)] public struct IN { public uint type; public KI ki; }
  [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out R r);
  [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr h, ref R p);
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
  [DllImport("user32.dll")] public static extern uint SendInput(uint n, IN[] i, int size);
  public static void Key(ushort scan, bool ext, bool up) {
    var i = new IN[1]; i[0].type = 1; i[0].ki.scan = scan;
    i[0].ki.flags = 0x0008u | (ext ? 0x0001u : 0u) | (up ? 0x0002u : 0u);
    SendInput(1, i, Marshal.SizeOf(typeof(IN)));
  }
}
'@
[W]::SetProcessDPIAware() | Out-Null
$scan = @{ ENTER = @(0x1C, $false); X = @(0x2D, $false); S = @(0x1F, $false); Z = @(0x2C, $false); A = @(0x1E, $false)
           UP = @(0x48, $true); DOWN = @(0x50, $true); LEFT = @(0x4B, $true); RIGHT = @(0x4D, $true); RSHIFT = @(0x36, $false)
           Q = @(0x10, $false); W = @(0x11, $false); E = @(0x12, $false); R = @(0x13, $false); SPACE = @(0x39, $false)
           F5 = @(0x3F, $false); ALT = @(0x38, $false) }
$p = Start-Process -FilePath $Exe -ArgumentList (@('--no-launcher', '--disc', "`"$root\disc\smt1_en.cue`"") + $GameArgs) -WorkingDirectory (Split-Path -Parent $Exe) -PassThru
$shot = 0; $burst = 0
function Get-Rect {
    $p.Refresh()
    $h = $p.MainWindowHandle
    if ($h -eq [IntPtr]::Zero) { return $null }
    $r = New-Object W+R
    [W]::GetClientRect($h, [ref]$r) | Out-Null
    $o = New-Object W+R
    [W]::ClientToScreen($h, [ref]$o) | Out-Null
    return @($o.L, $o.T, $r.Ri, $r.B, $h)
}
function Save-Shot([string]$name) {
    $r = Get-Rect
    if (-not $r) { Write-Output "$name : no window"; return }
    $bmp = New-Object Drawing.Bitmap $r[2], $r[3]
    $g = [Drawing.Graphics]::FromImage($bmp)
    $g.CopyFromScreen($r[0], $r[1], 0, 0, $bmp.Size)
    $bmp.Save("$outDir\$name.png", [Drawing.Imaging.ImageFormat]::Png)
    $g.Dispose(); $bmp.Dispose()
}
function Test-Map {  # city map on screen: the centre of the window is light (mean > 150 of 255); a battle is darker
    $r = Get-Rect
    if (-not $r) { return $false }
    $w = [int]($r[2] / 4); $h = [int]($r[3] / 4)
    $bmp = New-Object Drawing.Bitmap $w, $h
    $g = [Drawing.Graphics]::FromImage($bmp)
    $g.CopyFromScreen($r[0] + [int]($r[2] * 3 / 8), $r[1] + [int]($r[3] / 4), 0, 0, $bmp.Size)
    $sum = 0; $n = 0
    for ($y = 0; $y -lt $h; $y += 4) { for ($x = 0; $x -lt $w; $x += 4) { $c = $bmp.GetPixel($x, $y); $sum += $c.R + $c.G + $c.B; $n += 3 } }
    $g.Dispose(); $bmp.Dispose()
    return ($sum / $n) -gt 150
}
function Focus { $r = Get-Rect; if ($r) { [W]::SetForegroundWindow($r[4]) | Out-Null } }
try {
    $steps = @($Script -split '\s+' | Where-Object { $_ })
    $mark = 0; $jumps = 0
    for ($si = 0; $si -lt $steps.Count; $si++) {
        $st = $steps[$si]
        $p.Refresh()
        if ($p.HasExited) { Write-Output "game exited (code $($p.ExitCode)) before step $st"; break }
        switch -regex ($st) {
            '^w([\d.]+)$' { Start-Sleep -Milliseconds ([int]([double]$Matches[1] * 1000)) }
            '^k(\w+)(\*(\d+))?$' {
                $k = $scan[$Matches[1].ToUpper()]; $n = if ($Matches[3]) { [int]$Matches[3] } else { 1 }
                if (-not $k) { throw "unknown key $($Matches[1])" }
                Focus
                for ($i = 0; $i -lt $n; $i++) {
                    [W]::Key($k[0], $k[1], $false); Start-Sleep -Milliseconds 120
                    [W]::Key($k[0], $k[1], $true); Start-Sleep -Milliseconds 250
                }
            }
            '^h(\w+):(\d+)$' {
                $k = $scan[$Matches[1].ToUpper()]
                Focus
                [W]::Key($k[0], $k[1], $false); Start-Sleep -Milliseconds ([int]$Matches[2]); [W]::Key($k[0], $k[1], $true)
            }
            '^([du])(\w+)$' {  # dKEY = press and keep down, uKEY = release (bursts while walking)
                $k = $scan[$Matches[2].ToUpper()]
                if (-not $k) { throw "unknown key $($Matches[2])" }
                Focus
                [W]::Key($k[0], $k[1], $Matches[1] -eq 'u')
            }
            '^s$' { $shot++; Focus; Start-Sleep -Milliseconds 200; Save-Shot ("shot_{0:D2}" -f $shot); Write-Output "shot $shot" }
            '^b(\d+)$' {
                $burst++; Focus
                for ($i = 0; $i -lt [int]$Matches[1]; $i++) { Save-Shot ("burst{0}_{1:D2}" -f $burst, $i); Start-Sleep -Milliseconds 15 }
                Write-Output "burst $burst"
            }
            '^c(\w+)$' {  # copy the latest RAM dump (KONGO_RAM_DUMP) to <out>\NAME.bin after it refreshes
                if (-not $env:KONGO_RAM_DUMP) { throw "c$($Matches[1]) needs KONGO_RAM_DUMP" }
                $name = $Matches[1]; Start-Sleep -Milliseconds 2300
                Copy-Item $env:KONGO_RAM_DUMP "$outDir\$name.bin" -Force; Write-Output "ram $name"
            }
            '^m$' { $mark = $si; $jumps = 0 }
            '^jMAP:(\d+)$' {
                if ($jumps -lt [int]$Matches[1] -and (Test-Map)) { $jumps++; $si = $mark }
                else { Write-Output "loop ended after $jumps repeats" }
            }
            default { throw "bad step $st" }
        }
    }
} finally {
    $p.Refresh()
    if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue }
    Start-Sleep -Milliseconds 500
    Get-Process -Id $p.Id -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
}
if ($burst) { & python -I "$root\tools\dev\shake_detect.py" $outDir }
