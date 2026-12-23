# Smoke-tests a packaged Windows build: `--version` must print "Millenium Requester <version>" and
# `--smoke-test` must print "smoke-test ok", both with exit code 0. Runs headless (offscreen) with
# PATH reset to the Windows system folders and the Qt variables removed, so only the DLLs next to
# the exe are found. The exe is a GUI program: Start-Process -Wait is what waits for it.
#
# Usage: packaging\windows\smoke-test.ps1 -Version <x.y.z> -Exe <path to millenium_requester.exe>
param(
    [Parameter(Mandatory = $true)][string]$Version,
    [Parameter(Mandatory = $true)][string]$Exe
)
$ErrorActionPreference = 'Stop'
# PowerShell names ignore case: locals below must not reuse a parameter name ($Version, $Exe).

$Exe = (Resolve-Path $Exe).Path
$env:PATH = 'C:\Windows\System32;C:\Windows'
$env:QT_QPA_PLATFORM = 'offscreen'
foreach ($name in 'QT_PLUGIN_PATH', 'QML2_IMPORT_PATH', 'QT_ROOT_DIR', 'Qt6_DIR', 'QT_QPA_PLATFORM_PLUGIN_PATH') {
    Remove-Item -Path "Env:$name" -ErrorAction SilentlyContinue
}

function Invoke-App([string]$Option) {
    $out = Join-Path ([IO.Path]::GetTempPath()) "smoke-$([guid]::NewGuid()).out"
    $err = "$out.err"
    $p = Start-Process -FilePath $Exe -ArgumentList $Option -Wait -PassThru `
        -RedirectStandardOutput $out -RedirectStandardError $err
    $text = (Get-Content -Raw -Path $out -ErrorAction SilentlyContinue)
    $errText = (Get-Content -Raw -Path $err -ErrorAction SilentlyContinue)
    if ($null -eq $text) { $text = '' }
    Write-Host "$Option -> exit $($p.ExitCode): $($text.Trim())"
    if ($errText) { Write-Host "stderr: $($errText.Trim())" }
    if ($p.ExitCode -ne 0) { throw "$Option exited with $($p.ExitCode)" }
    return $text.Trim()
}

$versionOut = Invoke-App '--version'
if (-not ($versionOut -match [regex]::Escape("Millenium Requester $Version"))) {
    throw "--version did not print 'Millenium Requester $Version'"
}
$smokeOut = Invoke-App '--smoke-test'
if (-not ($smokeOut -match 'smoke-test ok')) {
    throw "--smoke-test did not print 'smoke-test ok'"
}
