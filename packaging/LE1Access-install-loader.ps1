# Installs the ASI loader the mod needs (LEBinkProxy), exactly as ME3Tweaks Mod Manager does it:
# its proxy as bink2w64.dll and its Bink build as bink2w64_original.dll, in Game\ME1\Binaries\Win64
# and Game\Launcher. Nothing of the game is renamed or kept: Steam's "Verify integrity of game files"
# restores the game's own bink2w64.dll.
#
# Both files are downloaded from ME3Tweaks' GitHub (ME3TweaksCore, the files Mod Manager embeds) at a
# pinned commit and checked against SHA-256 before anything is written. Windows PowerShell 5.1.

$ErrorActionPreference = 'Stop'

$commit = '17d1fadec0ee4dbaf2d82f1369017d83f57ff4b8'
$base = "https://raw.githubusercontent.com/ME3Tweaks/ME3TweaksCore/$commit/ME3TweaksCore/GameFilesystem/Bink/64"
$files = (
    (New-Object PSObject -Property ([ordered]@{ Source = 'bink2w64.dll'; Target = 'bink2w64.dll'
        Sha256 = '4B38BC4B4D1B2923A5BE3597B719751B0736B001175E201A5E76BFA6CB1A882F'; What = 'ASI loader 2.0.0.17' })),
    (New-Object PSObject -Property ([ordered]@{ Source = 'bink2w64_enhanced.dll'; Target = 'bink2w64_original.dll'
        Sha256 = '59DB3EE4DC7FF3A4CB74BBF4261BAF24B40C4109F23883E81061164ED904A04A'; What = 'Bink video library' }))
)
$folders = 'Game\ME1\Binaries\Win64', 'Game\Launcher'

function Fail($message) {
    Write-Host ''
    Write-Host "ERROR: $message"
    Write-Host 'Nothing was changed.'
    exit 1
}

$root = $PSScriptRoot
Write-Host 'LE1Access: installing the ASI loader (LEBinkProxy, as installed by ME3Tweaks Mod Manager).'

if (-not (Test-Path (Join-Path $root 'Game\ME1\Binaries\Win64\MassEffect1.exe'))) {
    Fail "this script is not in the Mass Effect Legendary Edition folder. Extract the whole archive into the folder that contains the Game folder, then run it again. Current folder: $root"
}
foreach ($folder in $folders) {
    if (-not (Test-Path (Join-Path $root $folder))) { Fail "folder $folder not found in $root." }
}
if (Get-Process -Name MassEffect1, MassEffectLauncher -ErrorAction SilentlyContinue) {
    Fail 'the game or its launcher is running. Close it, then run this again.'
}

# Already installed: skip the download.
$missing = @()
foreach ($folder in $folders) {
    foreach ($f in $files) {
        $path = Join-Path (Join-Path $root $folder) $f.Target
        if (-not (Test-Path $path) -or (Get-FileHash $path -Algorithm SHA256).Hash -ne $f.Sha256) {
            $missing += $path
        }
    }
}
if ($missing.Count -eq 0) {
    Write-Host 'The ASI loader is already installed. Nothing to do.'
    exit 0
}

[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
$ProgressPreference = 'SilentlyContinue'
$temp = Join-Path ([IO.Path]::GetTempPath()) ('LE1Access-loader-' + [Guid]::NewGuid())
New-Item -ItemType Directory $temp | Out-Null
try {
    foreach ($f in $files) {
        $out = Join-Path $temp $f.Source
        Write-Host "Downloading $($f.What)..."
        try {
            Invoke-WebRequest -UseBasicParsing -Uri "$base/$($f.Source)" -OutFile $out
        } catch {
            Fail "download failed: $($_.Exception.Message). Check the internet connection and try again."
        }
        if ((Get-FileHash $out -Algorithm SHA256).Hash -ne $f.Sha256) {
            Fail "the downloaded $($f.Source) is not the expected file."
        }
    }
    foreach ($folder in $folders) {
        foreach ($f in $files) {
            Copy-Item (Join-Path $temp $f.Source) (Join-Path (Join-Path $root $folder) $f.Target) -Force
        }
        Write-Host "Installed in $folder."
    }
} finally {
    Remove-Item -Recurse -Force $temp -ErrorAction SilentlyContinue
}

Write-Host ''
Write-Host 'Done. Start the game from Steam.'
exit 0
