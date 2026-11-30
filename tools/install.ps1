# Installer behind install.bat. Asks which game(s) and which cabinet, imports and checks the ROMs, gets the compiler
# and SDL3 when they are missing (asks before downloading), then builds each choice to its own exe with tools/build.py:
#   motoraid_twin.exe, motoraid_dx.exe, manx_twin.exe, manx_dx.exe (running it again adds the others).
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12

function Ask-Choice($question, $options) {
    Write-Host ''
    Write-Host $question
    for ($i = 0; $i -lt $options.Count; $i++) { Write-Host ('  {0}) {1}' -f ($i + 1), $options[$i]) }
    while ($true) {
        $a = Read-Host 'Choose a number'
        $n = 0
        if ([int]::TryParse($a, [ref]$n) -and $n -ge 1 -and $n -le $options.Count) { return $n }
    }
}

function Ask-YesNo($question) {
    while ($true) {
        $a = (Read-Host "$question (y/n)").Trim().ToLower()
        if ($a -eq 'y' -or $a -eq 'yes') { return $true }
        if ($a -eq 'n' -or $a -eq 'no') { return $false }
    }
}

# ---------------- Python ----------------
$py = $null; $pyPre = @()
foreach ($c in @(@('py', '-3'), @('python', $null))) {
    $pre = @($c[1] | Where-Object { $_ })
    try {
        $v = & $c[0] @pre --version 2>&1
        if ($LASTEXITCODE -eq 0 -and "$v" -match 'Python 3\.(\d+)' -and [int]$Matches[1] -ge 8) { $py = $c[0]; $pyPre = $pre; break }
    } catch { }
}
if (-not $py) {
    Write-Host 'Python 3 (3.8 or newer) is needed to build the games. Install it from https://www.python.org/downloads/'
    Write-Host '(tick "Add python.exe to PATH"), then run install.bat again.'
    exit 1
}
function Py { & $py @pyPre @args }

# ---------------- what to build ----------------
$g = Ask-Choice 'Which game do you want to build?' @('Motor Raid', 'Manx TT Superbike', 'Both')
$games = @()
if ($g -eq 1 -or $g -eq 3) { $games += 'motoraid' }
if ($g -eq 2 -or $g -eq 3) { $games += 'manxtt' }
$variants = @()
foreach ($game in $games) {
    $name = if ($game -eq 'motoraid') { 'Motor Raid' } else { 'Manx TT Superbike' }
    $c = Ask-Choice "$name : which version?" @('Twin (two-seat cabinet)', 'DX (Deluxe cabinet: moving bike, force feedback, extra sound board)')
    $short = if ($game -eq 'motoraid') { 'motoraid' } else { 'manx' }
    $variants += @{ game = $game; name = $name; variant = $(if ($c -eq 1) { "${short}_twin" } else { "${short}_dx" }) }
}
Write-Host ''
Write-Host 'Fun extras that mix the games (Manx TT soundtrack in Motor Raid, the Deluxe sound board in Motor Raid DX,'
Write-Host 'Motor Raid''s slide and camera in Manx TT) are built in when both games'' ROMs are imported.'

# ---------------- ROMs ----------------
foreach ($v in $variants) {
    while ($true) {
        Py tools/build.py check $v.variant | Out-Null
        if ($LASTEXITCODE -eq 0) { Write-Host "$($v.name): ROMs OK"; break }
        $hint = if ($v.variant -eq 'motoraid_dx') { 'motoraiddx.zip and motoraid.zip (MAME sets; DX also needs its parent)' }
                elseif ($v.game -eq 'motoraid') { 'motoraid.zip (MAME set)' } else { 'manxtt.zip (MAME set, Revision D)' }
        Write-Host ''
        Write-Host "$($v.name) ROMs: give the zip file(s) or folder(s) holding them, e.g. $hint."
        Write-Host 'Several can be given separated by ;  Files are found by checksum, any name. Empty answer to stop.'
        $paths = Read-Host 'ROM zip(s) or folder(s)'
        if (-not $paths.Trim()) { Write-Host 'Stopped: ROMs not found.'; exit 1 }
        Py tools/build.py import $v.game @($paths.Split(';') | ForEach-Object { $_.Trim().Trim('"') } | Where-Object { $_ })
    }
}
# the other game's ROMs, for the extras
$others = @('motoraid', 'manxtt') | Where-Object { $games -notcontains $_ }
foreach ($o in $others) {
    $n = if ($o -eq 'motoraid') { 'Motor Raid' } else { 'Manx TT' }
    $check = if ($o -eq 'motoraid') { 'motoraid_twin' } else { 'manx_dx' }
    Py tools/build.py check $check | Out-Null
    if ($LASTEXITCODE -ne 0 -and (Ask-YesNo "Do you also have the $n ROMs, for the extras?")) {
        $paths = Read-Host "$n ROM zip(s) or folder(s), separated by ;"
        if ($paths.Trim()) { Py tools/build.py import $o @($paths.Split(';') | ForEach-Object { $_.Trim().Trim('"') } | Where-Object { $_ }) }
    }
}

# ---------------- compiler and SDL3 ----------------
function Get-Release($repo, $pattern) {
    $r = Invoke-RestMethod -UseBasicParsing "https://api.github.com/repos/$repo/releases/latest" -Headers @{ 'User-Agent' = 'installer' }
    $a = $r.assets | Where-Object { $_.name -match $pattern } | Select-Object -First 1
    if (-not $a) { throw "no download matching $pattern in $repo" }
    return $a
}
function Get-Zip($asset, $dest) {
    $tmp = Join-Path $env:TEMP $asset.name
    Write-Host "Downloading $($asset.name) ..."
    Invoke-WebRequest -UseBasicParsing $asset.browser_download_url -OutFile $tmp
    Write-Host "Unpacking into $dest ..."
    New-Item -ItemType Directory -Force $dest | Out-Null
    Expand-Archive -Force $tmp $dest
    Remove-Item $tmp
}

$clang = Get-ChildItem -ErrorAction SilentlyContinue -Path (Join-Path $root 'tools') -Filter 'clang.exe' -Recurse -Depth 3 | Select-Object -First 1
if (-not $clang -and -not $env:CLANG_DIR) {
    $a = Get-Release 'mstorsjo/llvm-mingw' 'ucrt-x86_64\.zip$'
    $mb = [math]::Round($a.size / 1MB)
    Write-Host ''
    Write-Host "A compiler is needed: LLVM (clang, the llvm-mingw build: no Visual Studio needed), $($a.name), $mb MB,"
    Write-Host "from github.com/mstorsjo/llvm-mingw, into tools\."
    if (-not (Ask-YesNo 'Download it now?')) { Write-Host 'Stopped: no compiler.'; exit 1 }
    Get-Zip $a (Join-Path $root 'tools')
    $d = Get-ChildItem (Join-Path $root 'tools') -Directory -Filter 'llvm-mingw*' | Select-Object -First 1
    if ($d -and $d.Name -ne 'llvm-mingw') { Rename-Item $d.FullName 'llvm-mingw' }
}
if (-not (Get-ChildItem -ErrorAction SilentlyContinue (Join-Path $root 'tools\sdl3') -Directory -Filter 'SDL3-*')) {
    $a = Get-Release 'libsdl-org/SDL' '^SDL3-devel-3[\d.]+-VC\.zip$'
    $mb = [math]::Round($a.size / 1MB, 1)
    Write-Host ''
    Write-Host "SDL3 (sound) is needed: $($a.name), $mb MB, from github.com/libsdl-org/SDL, into tools\sdl3."
    if (-not (Ask-YesNo 'Download it now?')) { Write-Host 'Stopped: no SDL3.'; exit 1 }
    Get-Zip $a (Join-Path $root 'tools\sdl3')
}

# ---------------- build ----------------
$built = @()
foreach ($v in $variants) {
    Write-Host ''
    Write-Host "Building $($v.variant).exe (a few minutes) ..."
    Py tools/build.py build $v.variant
    if ($LASTEXITCODE -ne 0) { Write-Host "Build of $($v.variant) failed (see above)."; exit 1 }
    $built += "$($v.variant).exe"
}
Write-Host ''
Write-Host "Done: $($built -join ', ') in $root"
Write-Host 'Run them from this folder (they read roms\ and keep settings in nvram\). Run install.bat again to build another version.'
