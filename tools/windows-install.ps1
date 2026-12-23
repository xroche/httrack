# Install an MSBuild build of httrack into a prefix, as "make install" does.
# Run after building src\libhttrack.vcxproj and src\httrack.vcxproj:
#   pwsh tools/windows-install.ps1 -Prefix <dir> [-Platform x64|Win32|ARM64]
#
# <prefix>\bin\                    libhttrack.dll, httrack.exe and the vcpkg DLLs beside them
# <prefix>\lib\libhttrack.lib
# <prefix>\include\httrack\        the DevIncludes_DATA headers
# <prefix>\include\openssl\        htsbasenet.h includes it
# <prefix>\share\httrack\          lang\, lang.def, lang.indexes, templates\, winprofile-keys.tsv
# <prefix>\share\doc\httrack\      html\, license.txt, license-psl.txt, history.txt, greetings.txt, httrack-doc.html
# <prefix>\share\doc\httrack\THIRD-PARTY-NOTICES.txt
#
# Fails when a DLL it installs has no notice.

param(
    [Parameter(Mandatory = $true)][string]$Prefix,
    [ValidateSet("x64", "Win32", "ARM64")][string]$Platform = "x64"
)

$ErrorActionPreference = "Stop"
Set-StrictMode -Version Latest

$top = Split-Path -Parent $PSScriptRoot
$src = Join-Path $top "src"
$out = Join-Path $src "$Platform\Release"
$triplet = @{ x64 = "x64-windows"; Win32 = "x86-windows"; ARM64 = "arm64-windows" }[$Platform]

foreach ($f in @("libhttrack.dll", "libhttrack.lib", "httrack.exe")) {
    if (-not (Test-Path -LiteralPath (Join-Path $out $f))) { throw "missing $out\${f}, so build first" }
}

# vcpkg nests its tree one level down, as vcpkg_installed\<triplet>\<triplet>\.
$vcpkg = Join-Path $src "vcpkg_installed\$triplet"
$info = Join-Path $vcpkg "vcpkg\info"
$tree = Join-Path $vcpkg $triplet
if (-not (Test-Path -LiteralPath $info)) { throw "missing $info, so build with the vcpkg manifest first" }
# The dist tarball leaves debian\ out, because Debian overlays its own.
if (-not (Test-Path -LiteralPath (Join-Path $top "debian\copyright"))) { throw "missing debian\copyright, so run from a git checkout" }

function New-Dir([string]$path) {
    New-Item -ItemType Directory -Force -Path $path | Out-Null
    return $path
}

$bin = New-Dir (Join-Path $Prefix "bin")
$lib = New-Dir (Join-Path $Prefix "lib")
$inc = New-Dir (Join-Path $Prefix "include\httrack")
$share = New-Dir (Join-Path $Prefix "share\httrack")
$doc = New-Dir (Join-Path $Prefix "share\doc\httrack")

Copy-Item -LiteralPath (Join-Path $out "httrack.exe") -Destination $bin -Force
$dlls = @(Get-ChildItem -LiteralPath $out -Filter *.dll)
$dlls | Copy-Item -Destination $bin -Force
Copy-Item -LiteralPath (Join-Path $out "libhttrack.lib") -Destination $lib -Force

# Skip ../htsfeatures.h, because configure generates it and Windows runs no configure.
$am = Get-Content -LiteralPath (Join-Path $src "Makefile.am") -Raw
if ($am -notmatch '(?m)^DevIncludes_DATA\s*=((?:[^\n]*\\\r?\n)*[^\n]*)') { throw "no DevIncludes_DATA in src\Makefile.am" }
$headers = @($Matches[1] -split '[\s\\]+' | Where-Object { $_ -match '^[^/]+\.h$' })
if ($headers -notcontains "httrack-library.h") { throw "DevIncludes_DATA parsed wrong: $($headers -join ' ')" }
foreach ($h in $headers) { Copy-Item -LiteralPath (Join-Path $src $h) -Destination $inc -Force }
Remove-Item -LiteralPath (Join-Path $Prefix "include\openssl") -Recurse -Force -ErrorAction SilentlyContinue
Copy-Item -LiteralPath (Join-Path $tree "include\openssl") -Destination (Join-Path $Prefix "include") -Recurse -Force

$lang = New-Dir (Join-Path $share "lang")
Get-ChildItem -LiteralPath (Join-Path $top "lang") -Filter *.txt | Copy-Item -Destination $lang -Force
Copy-Item -LiteralPath (Join-Path $top "lang.def"), (Join-Path $top "lang.indexes"), (Join-Path $top "data\winprofile-keys.tsv") -Destination $share -Force
$templates = New-Dir (Join-Path $share "templates")
Get-ChildItem -LiteralPath (Join-Path $top "templates") -Filter *.html | Copy-Item -Destination $templates -Force
# Copy-Item nests a directory copied onto an existing one, so a rerun clears it first.
Remove-Item -LiteralPath (Join-Path $doc "html") -Recurse -Force -ErrorAction SilentlyContinue
Copy-Item -LiteralPath (Join-Path $top "html") -Destination $doc -Recurse -Force
Get-ChildItem -LiteralPath (Join-Path $doc "html") -Recurse -Filter "Makefile*" | Remove-Item -Force
foreach ($f in @("license.txt", "license-psl.txt", "history.txt", "greetings.txt", "httrack-doc.html")) {
    Copy-Item -LiteralPath (Join-Path $top $f) -Destination $doc -Force
}

# Write httrack's notices, then one section for each vcpkg port with a DLL in bin\.
$notices = [System.Text.StringBuilder]::new()
function Add-Notice([string]$title, [string]$file) {
    [void]$notices.AppendLine(("=" * 78)).AppendLine($title).AppendLine(("=" * 78)).AppendLine()
    [void]$notices.AppendLine((Get-Content -LiteralPath $file -Raw)).AppendLine()
}
Add-Notice "httrack (libhttrack.dll, httrack.exe)" (Join-Path $top "debian\copyright")
Add-Notice "httrack: GNU General Public License, version 3" (Join-Path $top "license.txt")
Add-Notice "httrack: Public Suffix List" (Join-Path $top "license-psl.txt")

$ports = [ordered]@{}
foreach ($dll in $dlls) {
    if ($dll.Name -eq "libhttrack.dll") { continue }
    $want = "$triplet/bin/$($dll.Name)"
    $list = Get-ChildItem -LiteralPath $info -Filter "*_$triplet.list" |
        Where-Object { (Get-Content -LiteralPath $_.FullName) -contains $want } | Select-Object -First 1
    if (-not $list) { throw "$($dll.Name) has no notice: no vcpkg port installs $want" }
    # A list file is named <port>_<version>_<triplet>.list.
    $port = $list.Name.Split("_")[0]
    if (-not $ports.Contains($port)) { $ports[$port] = [System.Collections.Generic.List[string]]::new() }
    $ports[$port].Add($dll.Name)
}
foreach ($port in $ports.Keys) {
    $copyright = Join-Path $tree "share\$port\copyright"
    if (-not (Test-Path -LiteralPath $copyright)) { throw "vcpkg port $port has no $copyright" }
    Add-Notice "$port ($($ports[$port] -join ', '))" $copyright
}
Set-Content -LiteralPath (Join-Path $doc "THIRD-PARTY-NOTICES.txt") -Value $notices.ToString() -Encoding utf8NoBOM -NoNewline

Write-Host "installed into $Prefix; notices for httrack and $($ports.Keys -join ', ')"
