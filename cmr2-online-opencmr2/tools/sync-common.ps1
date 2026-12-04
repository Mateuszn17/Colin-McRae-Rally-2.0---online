# Refreshes third_party/cmr2-online-common from ../cmr2-online/common
# (protocol, client session, game message filter, ENet). Run after changing
# the protocol in cmr2-online, then rebuild and run the tests.
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$source = Join-Path (Split-Path -Parent $root) 'cmr2-online\common'
$target = Join-Path $root 'third_party\cmr2-online-common'
if (-not (Test-Path $source)) { throw "Not found: $source" }
foreach ($dir in 'core', 'net') {
    Copy-Item -Recurse -Force (Join-Path $source "$dir\*") (Join-Path $target $dir)
}
Copy-Item -Recurse -Force (Join-Path $source 'third_party\*') (Join-Path $target 'third_party')
Write-Output "copied $source -> $target"
