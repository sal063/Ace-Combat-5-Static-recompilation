# Windows setup: gets the build tools if they are missing (asking first), then
# builds the game from your own disc image with setup_ac5.py.
#   Setup-AC5.bat                          (double-click; asks for the ISO)
#   Setup-AC5.bat -Disc "C:\path\to\game.iso" [-Jobs 4] [-Yes] [-DryRun]
#                 [-NoHud] [-HudZip "C:\path\to\actrilogy-hud-upgrade-v1.2.1.zip"]
# After the build it offers the HD HUD texture pack by OstrichMods, fetched
# from the link on its author's page (ostrichmods.com/trilogy.html).
# The tools come from MSYS2, including glslc (package shaderc) and the Vulkan
# headers, so the Vulkan SDK is not needed. Tools already installed are used as
# they are. An MSYS2 in MSYS2_ROOT or C:\msys64 is used; otherwise a private
# copy is downloaded into .tools\msys64 in this folder (or into C:\ac5-tools if
# this folder's path has spaces or non-English letters, which MSYS2 cannot
# handle). No game files are downloaded.
param([string]$Disc, [int]$Jobs = 0, [switch]$Yes, [switch]$DryRun, [switch]$NoHud, [string]$HudZip)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'   # Invoke-WebRequest is far faster without it
$repo = Split-Path (Split-Path $PSScriptRoot)

# The MSYS2 base archive, pinned: the file and SHA-256 published at
# https://github.com/msys2/msys2-installer/releases/tag/2026-11-20
$baseName = 'msys2-base-x86_64-20261120.sfx.exe'
$baseHash = '4F6DADFDB2C9BE5FC1938E30B635CB72BB4344C35E8B6FD225BC3250FCAB5897'
$baseUrls = @("https://github.com/msys2/msys2-installer/releases/download/2026-11-20/$baseName",
              "https://repo.msys2.org/distrib/x86_64/$baseName")

if ($repo -match '^[\x21-\x7e]+$') { $tools = Join-Path $repo '.tools' }
else { $tools = "$env:SystemDrive\ac5-tools" }
$private = Join-Path $tools 'msys64'
if ($env:MSYS2_ROOT) { $msys = $env:MSYS2_ROOT }
elseif (Test-Path 'C:\msys64\usr\bin\bash.exe') { $msys = 'C:\msys64' }
else { $msys = $private }
$isPrivate = ($msys -eq $private)
$ucrt = Join-Path $msys 'ucrt64'

function Say($t) { Write-Host $t }
# The HUD pack, pinned: version 1.2.1 as linked on the author's page.
$hudPage = 'https://ostrichmods.com/trilogy.html'
$hudUrl  = 'https://drive.google.com/uc?export=download&id=1xhYvVMScGS1uVN18_V6qh_PKPuvts9Vy'
$hudHash = '1FB4D7510C62071CB6C3CF3774B3D252A7A8F53DDD784F820B273891E7D3000F'

function Ask($q) {
    if ($Yes) { return $true }
    return (Read-Host "$q [y/N]") -match '^(y|yes)$'
}
function Msys($cmd) {
    $env:MSYSTEM = 'UCRT64'; $env:CHERE_INVOKING = '1'
    & "$msys\usr\bin\bash.exe" -lc $cmd | Out-Host
    return $LASTEXITCODE
}
function Get-Base {
    New-Item -ItemType Directory -Force $tools | Out-Null
    $file = Join-Path $tools $baseName
    foreach ($u in $baseUrls) {
        if (-not (Test-Path -LiteralPath $file)) {
            Say "Downloading $u"
            try { Invoke-WebRequest -Uri $u -OutFile "$file.part" -UseBasicParsing; Move-Item -Force "$file.part" $file }
            catch { Say "  failed: $($_.Exception.Message)"; continue }
        }
        if ((Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash -eq $baseHash) { return $file }
        Say "  the download does not match the expected SHA-256; discarding it"
        Remove-Item -LiteralPath $file
    }
    throw "Could not download MSYS2. Check the internet connection and run this again."
}
# A Python already on this PC, or $null. (The Microsoft Store placeholder fails.)
function Find-Python {
    foreach ($name in 'python', 'python3') {
        $cmd = Get-Command $name -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
        if (-not $cmd) { continue }
        try { & $cmd.Source -c 'import sys; sys.exit(sys.version_info < (3, 8))' | Out-Null } catch { continue }
        if ($LASTEXITCODE -eq 0) { return $cmd.Source }
    }
    return $null
}
function On-Path($name) { [bool](Get-Command $name -CommandType Application -ErrorAction SilentlyContinue) }
# MSYS2 packages still needed, judged by the files they provide.
function Get-Missing {
    $need = @()
    $gcc = "$ucrt\bin\gcc.exe"
    $old = $false
    if (Test-Path $gcc) {
        try { $old = [int]((& $gcc -dumpfullversion) -split '\.')[0] -lt 15 } catch { }
    }
    if ($old -or -not (Test-Path $gcc) -or -not (Test-Path "$ucrt\bin\c++.exe")) { $need += 'gcc' }
    if (-not (Test-Path "$ucrt\bin\pkg-config.exe")) { $need += 'pkgconf' }
    if (-not (Test-Path "$ucrt\lib\libSDL3.dll.a")) { $need += 'sdl3' }
    if (-not (Test-Path "$ucrt\bin\cmake.exe") -and -not (On-Path 'cmake')) { $need += 'cmake' }
    if (-not (Test-Path "$ucrt\bin\ninja.exe") -and -not (On-Path 'ninja')) { $need += 'ninja' }
    $sdk = $env:VULKAN_SDK
    if (-not (Test-Path "$ucrt\bin\glslc.exe") -and -not (On-Path 'glslc') -and
        -not ($sdk -and (Test-Path "$sdk\Bin\glslc.exe"))) { $need += 'shaderc' }
    if (-not ((Test-Path "$ucrt\include\vulkan\vulkan.h") -and (Test-Path "$ucrt\lib\libvulkan-1.dll.a")) -and
        -not ($sdk -and (Test-Path "$sdk\Include\vulkan\vulkan.h"))) {
        $need += 'vulkan-headers', 'vulkan-loader'
    }
    if (-not (Test-Path "$ucrt\bin\python.exe") -and -not (Find-Python)) { $need += 'python' }
    return $need | ForEach-Object { "mingw-w64-ucrt-x86_64-$_" }
}

Say "Ace Combat 5 setup"
Say "Folder: $repo"
Say ""

# 1. MSYS2 and the packages
$haveMsys = Test-Path "$msys\usr\bin\bash.exe"
if (-not $haveMsys) {
    if (-not $isPrivate) { throw "MSYS2_ROOT is $msys, but there is no MSYS2 there." }
    Say "The build tools are not here yet. They come from MSYS2: a private copy goes"
    Say "into $private (a download of a few hundred MB, about 2 GB on"
    Say "disk). Nothing is installed in Windows and no administrator rights are needed."
    if ($DryRun) { Say "(dry run: not downloading)" }
    else {
        if (-not (Ask "Download the build tools now?")) { throw "The build tools are needed. README.md says how to install them yourself." }
        $sfx = Get-Base
        Say "Unpacking MSYS2..."
        $p = Start-Process -FilePath $sfx -ArgumentList '-y', "-o$tools" -Wait -PassThru -WindowStyle Hidden
        if ($p.ExitCode -ne 0 -or -not (Test-Path "$msys\usr\bin\bash.exe")) { throw "Unpacking MSYS2 failed ($sfx, exit $($p.ExitCode))." }
        Remove-Item -LiteralPath $sfx
        Say "Starting MSYS2 for the first time (sets up its package signing keys)..."
        $null = Msys "true"
    }
}
$missing = @(Get-Missing)
if ($missing.Count) {
    Say "MSYS2 packages to install: $($missing -join ' ')"
    if ($DryRun) { Say "(dry run: not installing)" }
    else {
        if (-not ($isPrivate -or (Ask "Update MSYS2 in $msys and install them now?"))) {
            throw "Install them in an MSYS2 UCRT64 shell: pacman -S --needed $($missing -join ' ')"
        }
        if (-not (Test-Path "$msys\etc\pacman.d\gnupg\pubring.gpg") -and
            (Msys "pacman-key --init && pacman-key --populate msys2") -ne 0) {
            throw "Could not set up the MSYS2 package keys in $msys."
        }
        # The first update may only update pacman itself and close; the second finishes.
        $null = Msys "pacman -Syu --noconfirm"
        $null = Msys "pacman -Syu --noconfirm"
        if ((Msys "pacman -S --needed --noconfirm $($missing -join ' ')") -ne 0) { throw "pacman could not install the packages." }
    }
}

# 2. The disc image and the build
$py = Find-Python
if (-not $py -and (Test-Path "$ucrt\bin\python.exe")) { $py = "$ucrt\bin\python.exe" }
if (-not $py) {
    if ($DryRun) { Say "(dry run: no Python yet, so the rest cannot be shown)"; exit 0 }
    throw "Python 3 was not found."
}
Say "Build tools: $msys"
$setup = @('-u', "$repo\tools\setup\setup_ac5.py", '--msys2', $msys)
if ($Disc) {
    # A trailing \ before a closing quote would swallow the quote.
    if ($Disc -match ' ') { $Disc = $Disc.TrimEnd('\') }
    $setup += @('--disc', $Disc)
}
if ($Jobs -gt 0) { $setup += @('--jobs', "$Jobs") }
if ($DryRun) { $setup += '--dry-run' }
& $py @setup
$built = $LASTEXITCODE

# 3. The optional HD HUD pack. Never fails the setup.
function Install-Hud {
    $dest = Join-Path $repo 'texture_replacements\AC5-hud-upgrade'
    if (Test-Path -LiteralPath $dest) { Say "HD HUD pack: already installed."; return }
    Say ""
    Say "Optional: the HD HUD texture pack by OstrichMods (about 6 MB),"
    Say "$hudPage"
    Say "Its artwork belongs to its author and the game's owners: for your own use."
    if ($DryRun) { Say "(dry run: not downloading)"; return }
    if (-not $HudZip -and -not (Ask "Download and install it?")) { return }
    $zip = $HudZip
    if (-not $zip) {
        New-Item -ItemType Directory -Force $tools | Out-Null
        $zip = Join-Path $tools 'hud-pack.zip'
        Invoke-WebRequest -Uri $hudUrl -OutFile $zip -UseBasicParsing
    }
    if ((Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash -ne $hudHash) {
        Say "That file is not the expected version 1.2.1, so it was not installed."
        Say "Get it from $hudPage and put its SLUS-20851 images in texture_replacements."
        return
    }
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $archive = [IO.Compression.ZipFile]::OpenRead((Resolve-Path -LiteralPath $zip).Path)
    $prefix = 'SLUS-20851/replacements/hud-upgrade/'
    $n = 0
    try {
        foreach ($e in $archive.Entries) {
            $name = $e.FullName.Replace('\', '/')
            if (-not ($name.StartsWith($prefix) -and $name.EndsWith('.png'))) { continue }
            $rel = $name.Substring($prefix.Length)
            if ($rel -match '(^|/)\.\.?(/|$)|:') { continue }
            $out = Join-Path $dest $rel
            New-Item -ItemType Directory -Force (Split-Path $out) | Out-Null
            [IO.Compression.ZipFileExtensions]::ExtractToFile($e, $out, $true)
            $n++
        }
    } finally { $archive.Dispose() }
    if (-not $HudZip) { Remove-Item -LiteralPath $zip }
    Say "HD HUD pack installed ($n images)."
}
if ($built -eq 0 -and -not $NoHud) {
    try { Install-Hud } catch { Say "HD HUD pack not installed: $($_.Exception.Message)"; Say "You can get it from $hudPage" }
}
exit $built
