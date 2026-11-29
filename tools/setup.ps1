# Windows setup: double-click Setup.cmd. From your own copy of Rogue (the Steam release, or any
# folder with the DOS ROGUE.EXE) to the recompiled game, built only for the targets asked for:
#   pc   this computer (build\Release\rogue.exe, Visual Studio 2022)
#   3ds  a Nintendo 3DS (.3dsx + its files for the SD card), built in Docker (devkitpro/devkitarm)
#
#   Setup.cmd [-Game DIR] [-Targets pc,3ds] [-Yes] [-Force]
# Without -Game the Steam library is searched (Rogue is app 1443430). RECOMP_LAUNCHER=1 (the
# recomp launcher) skips the "Press Enter" at the end.
param([switch]$Force, [switch]$Yes, [Alias('GameDir')][string]$Game = "", [string]$Targets = 'pc')

$ErrorActionPreference = 'Stop'
$Root = Split-Path -Parent $PSScriptRoot
$Pcr = if ($env:PCRECOMP_HOME) { $env:PCRECOMP_HOME } else { Join-Path (Split-Path -Parent $Root) 'pcrecomp' }
$Log = Join-Path $Root 'setup.log'
Set-Location $Root
$T = @($Targets -split '[,\s]+' | Where-Object { $_ } | ForEach-Object { if ($_ -eq 'windows') { 'pc' } else { $_ } })
$WantPc = $T -contains 'pc'; $Want3ds = $T -contains '3ds'
$Steps = 3 + [int]$WantPc + [int]$Want3ds
$Files = 'ROGUE.EXE', 'ROGUE.PIC', 'ROGUE.SCR'
$ExeSha = 'FC81F9B5AD56BDC92493D9732D2E7140FB2D77B9B627BD81ED2ADDCAA7968109'   # the Steam release's ROGUE.EXE

function Log($t) { try { Add-Content -Path $Log -Value $t -Encoding UTF8 -ErrorAction Stop } catch {} }
function Say($t, $c = 'Gray') { Write-Host $t -ForegroundColor $c; Log $t }
function Pause-End { if (-not $env:RECOMP_LAUNCHER) { Read-Host "Press Enter to close" | Out-Null } }
function Step($n, $t) { Write-Host ""; Say "[$n/$Steps] $t" 'Cyan' }
function Fail($t) {
  Say ""; Say "Setup stopped: $t" 'Red'
  Say "The details are in $Log. Fix that and run Setup.cmd again; finished steps are skipped." 'Yellow'
  Pause-End; exit 1
}
function Ask($q) { if ($Yes) { Say "$q yes"; return $true }; $a = Read-Host "$q [Y/n]"; return -not ($a -match '^[nN]') }
function Refresh-Path { $env:Path = [Environment]::GetEnvironmentVariable('Path', 'Machine') + ';' + [Environment]::GetEnvironmentVariable('Path', 'User') }
function Exec([string[]]$cmd) {
  $old = $ErrorActionPreference; $ErrorActionPreference = 'Continue'
  $rest = @($cmd | Select-Object -Skip 1)
  & $cmd[0] @rest 2>&1 | ForEach-Object { Log "$_"; if ("$_" -match '^Setup stopped|^  |^ROGUE|error') { Write-Host "$_" } }
  $code = $LASTEXITCODE
  $ErrorActionPreference = $old
  return $code
}
function Winget($id, $what) {
  if (-not (Get-Command winget -ErrorAction SilentlyContinue)) { Fail "$what is needed and winget is missing: install it yourself, then run Setup.cmd again." }
  if (-not (Ask "  Install $what now (winget)?")) { Fail "$what is required." }
  Exec @('winget', 'install', '-e', '--id', $id, '--accept-package-agreements', '--accept-source-agreements') | Out-Null
  Refresh-Path
}

Log "==== setup $(Get-Date -Format s) targets $($T -join ',')"
if (-not ($WantPc -or $Want3ds)) { Fail "no target: -Targets pc, 3ds or pc,3ds" }
Say "Rogue - static recompilation setup" 'White'
Say "Building for: $((@($(if ($WantPc) { 'this PC' }), $(if ($Want3ds) { 'the 3DS' }) | Where-Object { $_ })) -join ' and ')"

# ---------------------------------------------------------------- tools
Step 1 "Checking the tools"
function Find-Python {
  foreach ($c in @(@('py', '-3'), @('python'), @('python3'))) {
    if (-not (Get-Command $c[0] -ErrorAction SilentlyContinue)) { continue }
    $old = $ErrorActionPreference; $ErrorActionPreference = 'Continue'
    $rest = @($c | Select-Object -Skip 1)
    $v = (& $c[0] @rest --version 2>&1 | Out-String).Trim()
    $ErrorActionPreference = $old
    if ($v -match '^Python 3\.(\d+)' -and [int]$Matches[1] -ge 8) { return ,$c }
  }
  return $null
}
$py = Find-Python
if (-not $py) { Winget 'Python.Python.3.12' 'Python 3.12 (about 30 MB)'; $py = Find-Python; if (-not $py) { Fail "Python installed, but Windows has not picked it up yet: run Setup.cmd again." } }
Say "  Python: $($py -join ' ')"
if (-not (Test-Path (Join-Path $Pcr 'tools\lift\lift16.py'))) {
  if (-not (Get-Command git -ErrorAction SilentlyContinue)) { Winget 'Git.Git' 'Git (about 60 MB)' }
  Say "  Fetching pcrecomp into $Pcr"
  if ((Exec @('git', 'clone', '-q', '--depth', '1', 'https://github.com/sp00nznet/pcrecomp', $Pcr)) -ne 0) { Fail "could not clone pcrecomp." }
}
Say "  pcrecomp: $Pcr"
if ($WantPc) {
  $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
  $findVs = { if (Test-Path $vswhere) { & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath } }
  if (-not (& $findVs)) {
    if (-not (Ask "  Install the Visual Studio 2022 Build Tools with the C++ workload now (winget, about 3 GB, asks for admin)?")) { Fail "Visual Studio 2022 with 'Desktop development with C++' is needed." }
    Exec @('winget', 'install', '-e', '--id', 'Microsoft.VisualStudio.2022.BuildTools', '--accept-package-agreements', '--accept-source-agreements',
           '--override', '--quiet --wait --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended') | Out-Null
    if (-not (& $findVs)) { Fail "the Visual Studio Build Tools did not install." }
  }
  Say "  Visual Studio: $(& $findVs)"
  if (-not (Get-Command cmake -ErrorAction SilentlyContinue)) {
    Winget 'Kitware.CMake' 'CMake (about 30 MB)'
    if (-not (Get-Command cmake -ErrorAction SilentlyContinue)) { Fail "CMake installed, but Windows has not picked it up yet: run Setup.cmd again." }
  }
}
if ($Want3ds) {
  $old = $ErrorActionPreference; $ErrorActionPreference = 'Continue'
  $null = & docker info 2>&1; $dockerOk = $LASTEXITCODE -eq 0
  $ErrorActionPreference = $old
  if (-not $dockerOk) { Fail "the 3DS build runs in Docker: install Docker Desktop and start it, then run Setup.cmd again." }
}

# ---------------------------------------------------------------- the game
Step 2 "Copying your copy of Rogue into game\"
function Is-Install([string]$d) { return ($d -and -not ($Files | Where-Object { -not (Test-Path (Join-Path $d $_)) })) }
function Find-Steam {
  $roots = @()
  foreach ($k in 'HKCU:\Software\Valve\Steam', 'HKLM:\SOFTWARE\WOW6432Node\Valve\Steam') {
    try { $roots += (Get-ItemProperty $k -ErrorAction Stop).SteamPath } catch {}
    try { $roots += (Get-ItemProperty $k -ErrorAction Stop).InstallPath } catch {}
  }
  foreach ($r in ($roots | Where-Object { $_ } | Select-Object -Unique)) {
    $libs = @($r)
    $vdf = Join-Path $r 'steamapps\libraryfolders.vdf'
    if (Test-Path $vdf) {
      $libs += (Select-String -Path $vdf -Pattern '"path"\s+"([^"]+)"' | ForEach-Object { $_.Matches[0].Groups[1].Value -replace '\\\\', '\' })
    }
    foreach ($l in $libs) {
      $d = Join-Path $l 'steamapps\common\Rogue\c\ROGUE'
      if (Is-Install $d) { return $d }
    }
  }
  return ""
}
if ((Is-Install 'game') -and -not $Force) {
  Say "  Already in game\ (skipping; -Force to copy again)."
} else {
  $Game = $Game.Trim('"', ' ')
  if ($Game -and -not (Is-Install $Game) -and (Is-Install (Join-Path $Game 'c\ROGUE'))) { $Game = Join-Path $Game 'c\ROGUE' }   # the Steam folder itself
  if (-not (Is-Install $Game)) {
    $Game = Find-Steam
    if ($Game) { Say "  Found it in your Steam library: $Game" }
  }
  while (-not (Is-Install $Game)) {
    if ($Yes) { Fail "Rogue was not found in Steam. Give the folder holding ROGUE.EXE with -Game." }
    $Game = (Read-Host "  The folder holding ROGUE.EXE, ROGUE.PIC and ROGUE.SCR").Trim('"', ' ')
    if (Is-Install (Join-Path $Game 'c\ROGUE')) { $Game = Join-Path $Game 'c\ROGUE' }
  }
  New-Item -ItemType Directory -Force 'game' | Out-Null
  foreach ($f in $Files) { Copy-Item (Join-Path $Game $f) (Join-Path 'game' $f) -Force }
  Say "  Copied $($Files -join ', ') from $Game"
}
$sha = (Get-FileHash 'game\ROGUE.EXE' -Algorithm SHA256).Hash
if ($sha -ne $ExeSha) { Say "  Note: this ROGUE.EXE is not the Steam release's (SHA-256 $sha); the lift may not fit it." 'Yellow' }

# ---------------------------------------------------------------- lift
Step 3 "Lifting ROGUE.EXE to C (a few seconds)"
$env:PCRECOMP_HOME = $Pcr
if ((Exec ($py + @('tools\lift.py'))) -ne 0) { Fail "the lift failed (see above)." }
$n = 4
if ($WantPc) {
  Step $n "Building build\Release\rogue.exe (a minute or two)"; $n++
  if ((Exec @('cmake', '-S', '.', '-B', 'build', '-G', 'Visual Studio 17 2022', '-A', 'Win32', "-DPCRECOMP_HOME=$Pcr")) -ne 0) { Fail "CMake could not configure the build." }
  if ((Exec @('cmake', '--build', 'build', '--config', 'Release')) -ne 0) { Fail "the build failed." }
}
if ($Want3ds) {
  Step $n "Building the 3DS version in Docker (a few minutes; the image is about 2 GB, once)"; $n++
  if ((Exec @('docker', 'run', '--rm', '-e', 'ROGUE_IN_DOCKER=1', '-v', "${Root}:/w/repo", '-v', "$((Resolve-Path $Pcr).Path):/w/pcrecomp", '-w', '/w/repo',
              'devkitpro/devkitarm', 'bash', 'tools/build3ds.sh', '/w/pcrecomp')) -ne 0) { Fail "the 3DS build failed." }
}

# ---------------------------------------------------------------- launchers
Step $n "Done"
if ($WantPc) {
  $lnk = Join-Path $Root 'Rogue (recomp).cmd'
  Set-Content -Path $lnk -Encoding ASCII -Value @('@echo off', 'cd /d "%~dp0"', 'start "" build\Release\rogue.exe %*')
  $lnk2 = Join-Path $Root 'Rogue - resume (recomp).cmd'
  Set-Content -Path $lnk2 -Encoding ASCII -Value @('@echo off', 'cd /d "%~dp0"', 'start "" build\Release\rogue.exe -- /r')
  Say "  $lnk" 'Green'
  Say "  $lnk2 (restores saves\rogue.sav, as RESUME.BAT did)" 'Green'
}
if ($Want3ds) { Say "  3DS: copy what is in 3ds-sd\ to your SD card's root (3ds\rogue.3dsx, 3ds\rogue\), then start Rogue from the Homebrew Launcher." 'Green' }
Pause-End
