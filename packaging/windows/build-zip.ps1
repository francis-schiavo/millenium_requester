# Builds the Windows zip from a configured and built tree (preset `release`):
#   <OutDir>\millenium-requester-<ver>-windows-x64.zip
# and leaves the unpacked folder in <BuildDir>\package\millenium-requester-<ver>-windows-x64 for
# installer.iss.
#
# Usage: packaging\windows\build-zip.ps1 <BuildDir> <OutDir> [-VcpkgBin <dir>]
#
# Installs the app (component "app") into the folder, runs windeployqt (Qt DLLs and plugins), copies
# the vcpkg DLLs (curl, nghttp2, zlib; curl uses Schannel, so there is no OpenSSL) and every Visual
# C++ runtime DLL of the Microsoft.VC*.CRT redist folder next to the exe, then
# zips the folder. Needs windeployqt on PATH (install-qt-action puts it there) and, for the runtime
# DLLs, a Visual Studio developer environment (VCToolsRedistDir).
param(
    [Parameter(Mandatory = $true, Position = 0)][string]$BuildDir,
    [Parameter(Mandatory = $true, Position = 1)][string]$OutDir,
    [string]$VcpkgBin = "$env:VCPKG_INSTALLATION_ROOT\installed\x64-windows\bin"
)
$ErrorActionPreference = 'Stop'

$BuildDir = (Resolve-Path $BuildDir).Path
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$OutDir = (Resolve-Path $OutDir).Path

$match = Select-String -Path (Join-Path $BuildDir 'CMakeCache.txt') -Pattern '^CMAKE_PROJECT_VERSION:STATIC=(.+)$'
if (-not $match) { throw "No CMAKE_PROJECT_VERSION in $BuildDir\CMakeCache.txt (configure first)" }
$version = $match.Matches[0].Groups[1].Value.Trim()
$name = "millenium-requester-$version-windows-x64"
$stage = Join-Path $BuildDir "package\$name"

if (Test-Path $stage) { Remove-Item -Recurse -Force $stage }
cmake --install $BuildDir --prefix $stage --component app
if ($LASTEXITCODE -ne 0) { throw "cmake --install failed ($LASTEXITCODE)" }

$exe = Join-Path $stage 'millenium_requester.exe'
if (-not (Test-Path $exe)) { throw "$exe was not installed" }

# The runtime DLLs are copied below as files; windeployqt would only add the vc_redist installer.
# qoffscreen: lets the packaged app run headless (--smoke-test in CI); qwindows is deployed anyway.
# A Widgets app needs neither software OpenGL (opengl32sw.dll) nor the shader compilers.
windeployqt --release --no-translations --no-compiler-runtime --no-opengl-sw `
    --no-system-d3d-compiler --include-plugins qoffscreen $exe
if ($LASTEXITCODE -ne 0) { throw "windeployqt failed ($LASTEXITCODE)" }
foreach ($dll in 'dxcompiler.dll', 'dxil.dll') {
    $path = Join-Path $stage $dll
    if (Test-Path $path) { Remove-Item -Force $path }
}
foreach ($plugin in 'qwindows.dll', 'qoffscreen.dll') {
    if (-not (Test-Path (Join-Path $stage "platforms\$plugin"))) { throw "windeployqt did not deploy platforms\$plugin" }
}

if (-not (Test-Path $VcpkgBin)) { throw "vcpkg bin directory $VcpkgBin not found" }
Copy-Item -Path (Join-Path $VcpkgBin '*.dll') -Destination $stage

if ($env:VCToolsRedistDir) {
    $crt = Get-ChildItem -Path (Join-Path $env:VCToolsRedistDir 'x64') -Directory -Filter 'Microsoft.VC*.CRT' |
        Select-Object -First 1
    if (-not $crt) { throw "No Microsoft.VC*.CRT folder under $env:VCToolsRedistDir\x64" }
    # Every DLL of the folder: the smoke test cannot catch a missing one (System32 has them all).
    $crtDlls = @(Get-ChildItem -Path $crt.FullName -File -Filter '*.dll')
    if ($crtDlls.Count -eq 0) { throw "No DLL in $($crt.FullName)" }
    foreach ($dll in $crtDlls) { Copy-Item -Path $dll.FullName -Destination $stage }
} else {
    Write-Warning 'VCToolsRedistDir is not set: the Visual C++ runtime DLLs are not bundled'
}

$zip = Join-Path $OutDir "$name.zip"
if (Test-Path $zip) { Remove-Item -Force $zip }
Compress-Archive -Path $stage -DestinationPath $zip
Write-Output $zip
