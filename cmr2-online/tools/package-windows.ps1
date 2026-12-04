# Makes the Windows release package from the builds of both presets:
#   dist/cmr2online-<version>.zip
#     cmr2online-<version>/
#       server/cmr2-server.exe, server/cmr2-server-console.exe
#       player/cmr2online-updater.exe
#       INSTRUKCJA.txt, INSTRUCTIONS.txt, LICENSE.txt (GPLv3), LICENSE-ENet.txt, SHA256SUMS.txt
#
# Build first (Visual Studio developer prompt, x86 and x64):
#   cmake --preset windows-x86 && cmake --build --preset windows-x86
#   cmake --preset windows-x64 && cmake --build --preset windows-x64
# then:  powershell -File tools\package-windows.ps1 -Version 1.0
param([string]$Version = "1.0")
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$name = "cmr2online-$Version"
$out = Join-Path $root "dist\$name"
$zip = Join-Path $root "dist\$name.zip"

$files = [ordered]@{
    "server\cmr2-server.exe"         = "build\windows-x64\bin\cmr2-server.exe"
    "server\cmr2-server-console.exe" = "build\windows-x64\bin\cmr2-server-console.exe"
    "player\cmr2online-updater.exe"  = "build\windows-x86\bin\cmr2online-updater.exe"
    "INSTRUKCJA.txt"                 = "docs\release\INSTRUKCJA.txt"
    "INSTRUCTIONS.txt"               = "docs\release\INSTRUCTIONS.txt"
    "LICENSE-ENet.txt"               = "docs\release\LICENSE-ENet.txt"
    "LICENSE.txt"                    = "..\LICENSE"
}
if (Test-Path $out) { Remove-Item -Recurse -Force $out }
foreach ($target in $files.Keys) {
    $source = Join-Path $root $files[$target]
    if (-not (Test-Path $source)) { throw "missing: $source (build both presets first)" }
    $dest = Join-Path $out $target
    New-Item -ItemType Directory -Force (Split-Path -Parent $dest) | Out-Null
    Copy-Item $source $dest
}
$sums = foreach ($f in "player/cmr2online-updater.exe", "server/cmr2-server-console.exe", "server/cmr2-server.exe") {
    "{0}  {1}" -f (Get-FileHash (Join-Path $out $f) -Algorithm SHA256).Hash.ToLower(), $f
}
[IO.File]::WriteAllLines((Join-Path $out "SHA256SUMS.txt"), [string[]]$sums)

# Zip with '/' in the entry names (Compress-Archive of Windows PowerShell 5.1 writes '\').
Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
if (Test-Path $zip) { Remove-Item -Force $zip }
$archive = [IO.Compression.ZipFile]::Open($zip, [IO.Compression.ZipArchiveMode]::Create)
try {
    Get-ChildItem $out -Recurse -File | Sort-Object FullName | ForEach-Object {
        $entry = $name + "/" + $_.FullName.Substring($out.Length + 1).Replace('\', '/')
        [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile($archive, $_.FullName, $entry,
            [IO.Compression.CompressionLevel]::Optimal)
    }
} finally {
    $archive.Dispose()
}
"package: $zip"
