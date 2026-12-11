<#
.SYNOPSIS
    Creates the distributable Open Audio Editor packages from a finished build.

.DESCRIPTION
    1. Installs the build into a staging folder (exe, bundled FFmpeg, licenses).
    2. Runs windeployqt to add the Qt runtime (including Qt Multimedia) and compiler runtime.
    3. Produces:
         dist/OpenAudioEditor-<version>-win64-portable.zip
         dist/OpenAudioEditor-<version>-win64-setup.exe   (with -Installer; needs Inno Setup 6)
         dist/SHA256SUMS.txt
#>
param(
    [string]$BuildDir = (Join-Path $PSScriptRoot "..\build"),
    [string]$OutDir = (Join-Path $PSScriptRoot "..\dist"),
    [string]$QtDir = $env:QT_ROOT_DIR,
    [switch]$Installer
)
$ErrorActionPreference = "Stop"
$root = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot ".."))
$BuildDir = [IO.Path]::GetFullPath($BuildDir)
$OutDir = [IO.Path]::GetFullPath($OutDir)

$cmakeLists = Get-Content (Join-Path $root "CMakeLists.txt") -Raw
if ($cmakeLists -notmatch 'VERSION\s+(\d+\.\d+\.\d+)') { throw "Could not read the project version from CMakeLists.txt" }
$Version = $Matches[1]
Write-Host "Packaging Open Audio Editor $Version"

$stage = Join-Path $OutDir "OpenAudioEditor-$Version"
if (Test-Path $stage) { Remove-Item $stage -Recurse -Force }
New-Item -ItemType Directory -Force $OutDir | Out-Null

cmake --install $BuildDir --prefix $stage --config Release
if ($LASTEXITCODE) { throw "cmake --install failed" }
foreach ($f in "OpenAudioEditor.exe", "ffmpeg.exe", "ffprobe.exe") {
    if (-not (Test-Path (Join-Path $stage $f))) { throw "$f is missing from the package (did you run scripts/fetch-ffmpeg.ps1?)" }
}

$deploy = if ($QtDir) { Join-Path $QtDir "bin\windeployqt.exe" } else { (Get-Command windeployqt.exe -ErrorAction Stop).Source }
& $deploy --release --compiler-runtime --no-translations --no-system-d3d-compiler --no-opengl-sw `
    --skip-plugin-types "networkinformation,qmltooling,generic,tls" (Join-Path $stage "OpenAudioEditor.exe")
if ($LASTEXITCODE) { throw "windeployqt failed" }

# Smoke test: the packaged app finds its own FFmpeg and can write and read every lossy and lossless format.
$test = Start-Process -FilePath (Join-Path $stage "OpenAudioEditor.exe") -ArgumentList "--self-test" -Wait -PassThru -WindowStyle Hidden
if ($test.ExitCode -ne 0) { throw "Packaged app failed its self-test (exit code $($test.ExitCode)); FFmpeg or Qt deployment is broken." }
Write-Host "Package self-test passed"

$zip = Join-Path $OutDir "OpenAudioEditor-$Version-win64-portable.zip"
if (Test-Path $zip) { Remove-Item $zip -Force }
Compress-Archive -Path $stage -DestinationPath $zip -CompressionLevel Optimal
$artifacts = @($zip)

if ($Installer) {
    $iscc = (Get-Command iscc.exe -ErrorAction SilentlyContinue).Source
    if (-not $iscc) {
        $iscc = @("${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe", "$env:ProgramFiles\Inno Setup 6\ISCC.exe",
                  "$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe") | Where-Object { Test-Path $_ } | Select-Object -First 1
    }
    if (-not $iscc) { throw "Inno Setup 6 (ISCC.exe) not found" }
    & $iscc "/DAppVersion=$Version" "/DSourceDir=$stage" "/DOutputDir=$OutDir" (Join-Path $root "installer\OpenAudioEditor.iss")
    if ($LASTEXITCODE) { throw "Inno Setup failed" }
    $artifacts += Join-Path $OutDir "OpenAudioEditor-$Version-win64-setup.exe"
}

$sums = foreach ($a in $artifacts) { "{0}  {1}" -f (Get-FileHash $a -Algorithm SHA256).Hash.ToLower(), (Split-Path $a -Leaf) }
Set-Content -Path (Join-Path $OutDir "SHA256SUMS.txt") -Value $sums
$artifacts | ForEach-Object { Write-Host ("  {0}  ({1:N1} MB)" -f (Split-Path $_ -Leaf), ((Get-Item $_).Length / 1MB)) }
