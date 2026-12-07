# Dev test: measure the game's own frame rate (distinct images per second) from fast captures of a small window region.
# Starts the recompiled game, optionally taps keys first, samples the region for -Seconds, prints the rate, closes the game.
#   powershell -ExecutionPolicy Bypass -File tools\dev\frame_rate.ps1 -Before "w30 kENTER w6" -Seconds 4
# -Trace <file.csv> writes "ms,mean brightness" per sample (compare animation periods between 30 and 60).
# Steps: wN wait · kKEY[*n] tap (n times) · hKEY:ms hold for ms · dKEY hold during the measurement. Region (-X -Y -W -H) is in client-area pixels; it must contain something that moves every game frame.
param([string]$Before = 'w30', [string]$Env = '', [double]$Seconds = 4, [int]$X = 0, [int]$Y = 0, [int]$W = 0, [int]$H = 0, [string]$Exe = '', [string]$Trace = '')
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
if (-not $Exe) { $Exe = "$root\port\Kongo\build-release\Kongo.exe" }
Add-Type -AssemblyName System.Drawing
Add-Type -ReferencedAssemblies System.Drawing @'
using System; using System.Drawing; using System.Drawing.Imaging; using System.Runtime.InteropServices;
using System.Collections.Generic; using System.Diagnostics;
public static class FR {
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
  // Sample the screen rectangle as fast as possible; return "samples changes intervals_ms(csv)".
  public static string Sample(int x, int y, int w, int h, double seconds, string trace) {
    var tr = string.IsNullOrEmpty(trace) ? null : new System.IO.StreamWriter(trace);
    var bmp = new Bitmap(w, h, PixelFormat.Format32bppArgb); var g = Graphics.FromImage(bmp);
    var sw = Stopwatch.StartNew(); long prev = 0; double lastChange = -1; int samples = 0, changes = 0;
    var gaps = new List<string>(); var buf = new byte[w * h * 4];
    while (sw.Elapsed.TotalSeconds < seconds) {
      g.CopyFromScreen(x, y, 0, 0, bmp.Size); samples++;
      var d = bmp.LockBits(new Rectangle(0, 0, w, h), ImageLockMode.ReadOnly, bmp.PixelFormat);
      Marshal.Copy(d.Scan0, buf, 0, buf.Length); bmp.UnlockBits(d);
      long hsh = 1469598103934665603; for (int i = 0; i < buf.Length; i += 4) hsh = (hsh ^ (buf[i] | buf[i+1] << 8 | buf[i+2] << 16)) * 1099511628211;
      double t = sw.Elapsed.TotalMilliseconds;
      if (tr != null) { long sum = 0; for (int i = 0; i < buf.Length; i += 4) sum += buf[i] + buf[i+1] + buf[i+2]; tr.WriteLine(((int)t) + "," + (sum / (double)(w * h * 3)).ToString("F3", System.Globalization.CultureInfo.InvariantCulture)); }
      if (samples > 1 && hsh != prev) { changes++; if (lastChange >= 0) gaps.Add(((int)(t - lastChange)).ToString()); lastChange = t; }
      prev = hsh;
    }
    g.Dispose(); bmp.Dispose(); if (tr != null) tr.Dispose();
    return samples + " " + changes + " " + string.Join(",", gaps);
  }
}
'@
[FR]::SetProcessDPIAware() | Out-Null
$scan = @{ ENTER = @(0x1C, $false); X = @(0x2D, $false); S = @(0x1F, $false); UP = @(0x48, $true); DOWN = @(0x50, $true)
           LEFT = @(0x4B, $true); RIGHT = @(0x4D, $true); A = @(0x1E, $false); Z = @(0x2C, $false) }
if ($Env) { foreach ($kv in $Env -split ';(?=[A-Za-z_][A-Za-z0-9_]*=)') { $n, $v = $kv -split '=', 2; Set-Item "env:$n" $v } }
$p = Start-Process -FilePath $Exe -ArgumentList @('--no-launcher', '--disc', "`"$root\disc\smt1_en.cue`"") -WorkingDirectory (Split-Path -Parent $Exe) -PassThru
$held = @()
try {
    foreach ($st in ($Before -split '\s+' | Where-Object { $_ })) {
        switch -regex ($st) {
            '^w([\d.]+)$' { Start-Sleep -Milliseconds ([int]([double]$Matches[1] * 1000)) }
            '^k(\w+)(\*(\d+))?$' {  # tap a key (n times with *n, like play_script.ps1)
                $p.Refresh(); [FR]::SetForegroundWindow($p.MainWindowHandle) | Out-Null
                $k = $scan[$Matches[1].ToUpper()]; $n = if ($Matches[3]) { [int]$Matches[3] } else { 1 }
                for ($i = 0; $i -lt $n; $i++) {
                    [FR]::Key($k[0], $k[1], $false); Start-Sleep -Milliseconds 120; [FR]::Key($k[0], $k[1], $true)
                    if ($i + 1 -lt $n) { Start-Sleep -Milliseconds 250 }
                }
            }
            '^h(\w+):(\d+)$' {  # hold a key for N ms, then release (walk a set distance before measuring)
                $p.Refresh(); [FR]::SetForegroundWindow($p.MainWindowHandle) | Out-Null
                $k = $scan[$Matches[1].ToUpper()]; [FR]::Key($k[0], $k[1], $false)
                Start-Sleep -Milliseconds ([int]$Matches[2]); [FR]::Key($k[0], $k[1], $true)
            }
            '^d(\w+)$' {  # press and keep held through the measurement (released at the end)
                $p.Refresh(); [FR]::SetForegroundWindow($p.MainWindowHandle) | Out-Null
                $k = $scan[$Matches[1].ToUpper()]; [FR]::Key($k[0], $k[1], $false); $held += , $k
            }
            default { throw "bad step $st" }
        }
    }
    $p.Refresh(); $hwnd = $p.MainWindowHandle
    [FR]::SetForegroundWindow($hwnd) | Out-Null; Start-Sleep -Milliseconds 300
    $c = New-Object FR+R; [FR]::GetClientRect($hwnd, [ref]$c) | Out-Null
    $o = New-Object FR+R; [FR]::ClientToScreen($hwnd, [ref]$o) | Out-Null
    if ($W -le 0) { $W = $c.Ri; $H = $c.B }
    $r = ([FR]::Sample($o.L + $X, $o.T + $Y, $W, $H, $Seconds, $Trace)) -split ' '
    $gaps = if ($r.Count -gt 2 -and $r[2]) { $r[2] -split ',' | ForEach-Object { [int]$_ } } else { @() }
    $rate = [double]$r[1] / $Seconds
    $span = ($gaps | Measure-Object -Sum).Sum
    "duracao do movimento (1a a ultima imagem nova): $span ms"
    "amostras: $($r[0]) ($([int]($r[0] / $Seconds))/s) | imagens novas: $($r[1]) = $([math]::Round($rate, 1)) por segundo"
    if ($gaps.Count) {
        $grp = $gaps | Group-Object { [math]::Round($_ / 16.68) } | Sort-Object Count -Descending | Select-Object -First 4
        "intervalo entre imagens novas (em VBlanks de 16,7 ms): " + (($grp | ForEach-Object { "$($_.Name)x: $($_.Count)" }) -join ', ')
    }
} finally {
    foreach ($k in $held) { [FR]::Key($k[0], $k[1], $true) }
    $p.Refresh(); if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue }
    Start-Sleep -Milliseconds 500
    "jogo aberto apos teste: " + @(Get-Process -Id $p.Id -ErrorAction SilentlyContinue).Count
}
