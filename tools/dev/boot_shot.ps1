# Dev test: start the recompiled game, capture its window after N seconds (several shots), then close it.
#   powershell -ExecutionPolicy Bypass -File tools\dev\boot_shot.ps1 -Out build\shots -Seconds 30
# Every test run ends by killing the game (user rule: close the game after testing).
param([string]$Out = 'build\shots', [int]$Seconds = 30, [int]$Shots = 4, [string]$Exe = '')
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
if (-not $Exe) { $Exe = "$root\port\Kongo\build-release\Kongo.exe" }
New-Item -ItemType Directory -Force "$root\$Out" | Out-Null
Add-Type -AssemblyName System.Drawing
Add-Type @'
using System; using System.Runtime.InteropServices;
public static class W {
  [StructLayout(LayoutKind.Sequential)] public struct R { public int L, T, Ri, B; }
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out R r);
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
}
'@
[W]::SetProcessDPIAware() | Out-Null
$p = Start-Process -FilePath $Exe -ArgumentList @('--no-launcher', '--disc', "`"$root\disc\smt1_en.cue`"") -WorkingDirectory (Split-Path -Parent $Exe) -PassThru
try {
    $step = [Math]::Max(1, [int]($Seconds / $Shots))
    for ($i = 1; $i -le $Shots; $i++) {
        Start-Sleep -Seconds $step
        $p.Refresh()
        if ($p.HasExited) { Write-Output "game exited early (code $($p.ExitCode))"; break }
        $h = $p.MainWindowHandle
        if ($h -eq [IntPtr]::Zero) { Write-Output "shot $i : no window yet"; continue }
        [W]::SetForegroundWindow($h) | Out-Null
        Start-Sleep -Milliseconds 300
        $r = New-Object W+R
        [W]::GetWindowRect($h, [ref]$r) | Out-Null
        $bmp = New-Object Drawing.Bitmap ($r.Ri - $r.L), ($r.B - $r.T)
        $g = [Drawing.Graphics]::FromImage($bmp)
        $g.CopyFromScreen($r.L, $r.T, 0, 0, $bmp.Size)
        $f = "$root\$Out\shot_$i.png"
        $bmp.Save($f, [Drawing.Imaging.ImageFormat]::Png)
        $g.Dispose(); $bmp.Dispose()
        Write-Output "shot $i : $f ($($r.Ri - $r.L)x$($r.B - $r.T))"
    }
} finally {
    if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force }
    & taskkill /F /T /PID $p.Id 2>$null | Out-Null
}
