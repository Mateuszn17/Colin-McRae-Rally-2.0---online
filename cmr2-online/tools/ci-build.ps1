# Builds and tests one preset in GitHub Actions (or locally): finds Visual
# Studio with vswhere, runs configure / build / ctest in its developer
# environment, prints everything, and on failure repeats the lines that matter
# (compiler errors, failed tests) as ::error:: annotations - those can be read
# on the run's page and through the API without signing in.
#   powershell -File tools\ci-build.ps1 -Preset windows-x86 -Vcvars vcvarsamd64_x86.bat
param(
    [Parameter(Mandatory = $true)][string]$Preset,
    [Parameter(Mandatory = $true)][string]$Vcvars
)
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { Write-Output '::error::Visual Studio with C++ not found'; exit 1 }
$bat = Join-Path $vs "VC\Auxiliary\Build\$Vcvars"
Write-Output "Visual Studio: $vs"
$log = Join-Path $root "build-$Preset.log"
$command = "call `"$bat`" >nul && cmake --preset $Preset && cmake --build --preset $Preset && ctest --preset $Preset --output-on-failure"
cmd /c "$command 2>&1" | Tee-Object -FilePath $log
$code = $LASTEXITCODE
if ($code -ne 0) {
    $lines = Select-String -Path $log -Pattern ': error |error C\d|error LNK|FAIL|Failed|\*\*\*|CMake Error|not found' |
        Select-Object -Last 20
    foreach ($l in $lines) {
        $text = $l.Line.Trim() -replace '%', '%25'
        Write-Output "::error::[$Preset] $text"
    }
    exit $code
}
