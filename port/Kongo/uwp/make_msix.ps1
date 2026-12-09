# T075: packs the staged UWP folder (port/Kongo/build-uwp/AppX, from stage_uwp.py) into a signed .msix for sideloading
# (Xbox One X Dev Mode through the Device Portal, or a PC). Signed with a self-signed test certificate "CN=Kongo"
# (the manifest's Publisher), created once in CurrentUser\My; its public part goes beside the .msix as Kongo.cer
# (a PC must trust it to install: Cert:\LocalMachine\TrustedPeople; Dev Mode on Xbox does not ask).
#   powershell -ExecutionPolicy Bypass -File port\Kongo\uwp\make_msix.ps1 [-Lite]
# -Lite leaves out the HD FMVs (fmv_hd) and HD textures (textures): ~270 MB instead of ~4.9 GB. The Xbox Dev Mode
# install area is small (the 4.85 GB package failed there with 0x80070070, "not enough space"); without them the game
# shows the original FMVs and textures.
param(
    [string]$AppX = "$PSScriptRoot\..\build-uwp\AppX",
    [string]$Out  = "$PSScriptRoot\..\build-uwp\msix",
    [switch]$Lite
)
$ErrorActionPreference = 'Stop'
$kit = 'C:\Program Files (x86)\Windows Kits\10\bin\10.0.26100.0\x64'
$AppX = (Resolve-Path $AppX).Path
New-Item -ItemType Directory -Force $Out | Out-Null
$Out = (Resolve-Path $Out).Path

$xml = [xml](Get-Content "$AppX\AppxManifest.xml")
$ver = $xml.Package.Identity.Version
$pub = $xml.Package.Identity.Publisher
$msix = Join-Path $Out ("Kongo.SMT1_${ver}_x64" + $(if ($Lite) { '_lite' } else { '' }) + '.msix')
$skip = @("$AppX\microsoft.system.package.metadata\*")
if ($Lite) { $skip += "$AppX\fmv_hd\*", "$AppX\textures\*" }

# mapping file: every staged file except what registering the loose folder added (microsoft.system.package.metadata)
$map = Join-Path $Out 'files.map'
$lines = @('[Files]')
Get-ChildItem $AppX -Recurse -File | Where-Object { $f = $_.FullName; -not ($skip | Where-Object { $f -like $_ }) } |
    ForEach-Object { $lines += ('"{0}" "{1}"' -f $_.FullName, $_.FullName.Substring($AppX.Length + 1)) }
[IO.File]::WriteAllLines($map, $lines, (New-Object Text.UTF8Encoding $false))
"{0} files" -f ($lines.Count - 1)

& "$kit\makeappx.exe" pack /f $map /p $msix /o /h SHA256 | Select-Object -Last 2
if ($LASTEXITCODE) { throw "makeappx failed ($LASTEXITCODE)" }
Remove-Item $map

# test certificate (code signing), reused once made
$cert = Get-ChildItem Cert:\CurrentUser\My | Where-Object { $_.Subject -eq $pub -and $_.NotAfter -gt (Get-Date) -and $_.HasPrivateKey } |
    Select-Object -First 1
if (-not $cert) {
    $cert = New-SelfSignedCertificate -Type Custom -Subject $pub -KeyUsage DigitalSignature -FriendlyName 'Kongo test signing' `
        -CertStoreLocation Cert:\CurrentUser\My -NotAfter (Get-Date).AddYears(5) `
        -TextExtension @('2.5.29.37={text}1.3.6.1.5.5.7.3.3', '2.5.29.19={text}')
    "created test certificate $($cert.Thumbprint)"
}
Export-Certificate -Cert $cert -FilePath (Join-Path $Out 'Kongo.cer') | Out-Null

& "$kit\signtool.exe" sign /fd SHA256 /sha1 $cert.Thumbprint /s My $msix | Select-Object -Last 1
if ($LASTEXITCODE) { throw "signtool failed ($LASTEXITCODE)" }
"{0}  {1:N2} GiB" -f $msix, ((Get-Item $msix).Length / 1GB)
