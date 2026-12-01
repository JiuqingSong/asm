# Releases AsmPerfect 86 to a server that runs it from a clone of this repo (deploy/setup-server.sh):
#   1. checks that everything is committed and pushed (the server pulls from GitHub);
#   2. builds the Windows native program and runs its tests -> artifacts\AsmPerfect86-<version>.exe,
#      version 0.<commit count> (the same number the web app shows);
#   3. updates the server: ssh <server> ~/asmperfect/deploy/update-server.sh (pull, rebuild, restart);
#   4. uploads the .exe to the server's downloads (deploy\publish.ps1), where the page offers it.
#
#   deploy.bat                          asks for the server
#   deploy.bat -Server user@host        or an ssh host alias; $env:ASM86_DEPLOY_SERVER also works
#   deploy.bat -NoExe                   only update the server
#
# Needs ssh key login to the server, and Zig (setup.bat) for the native build.
# Windows PowerShell 5.1 reads scripts without a BOM as ANSI: keep this file ASCII-only.

param(
    [string]$Server = $env:ASM86_DEPLOY_SERVER,
    [switch]$NoExe
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$port = 8075
$downloads = '/srv/asmperfect/downloads'

# Runs a native program; its stderr isn't an error (PowerShell 5.1 thinks so), only its exit code counts.
function Invoke-Native([scriptblock]$Command, [string]$Failure) {
    $ErrorActionPreference = 'Continue'
    & $Command 2>&1 | ForEach-Object { "$_" }
    if ($LASTEXITCODE -ne 0) { throw $Failure }
}

if (-not $Server) { $Server = (Read-Host 'Server to deploy to (ssh target: user@host or a host alias)').Trim() }
if ($Server -notmatch '^[A-Za-z0-9._@-]+$') { throw "'$Server' doesn't look like an ssh target (user@host or a host alias)." }

# 1. A release is what is on GitHub: the server pulls it.
if (git -C $root status --porcelain) { throw 'There are uncommitted changes. Commit and push first.' }
Invoke-Native { git -C $root fetch --quiet } 'git fetch failed.'
if ((git -C $root rev-parse HEAD) -ne (git -C $root rev-parse '@{u}')) { throw 'This commit is not what GitHub has. Push (or pull) first.' }
$version = "0.$((git -C $root rev-list --count HEAD).Trim())"
Write-Host "AsmPerfect 86 $version -> $Server"

# 2. The native program (built apart from native\build, which may be in use).
if (-not $NoExe) {
    $out = Join-Path $root 'artifacts'
    $build = Join-Path $out 'build'
    New-Item -ItemType Directory -Force $build | Out-Null
    & (Join-Path $root 'native\build.ps1') -OutputDirectory $build
    Invoke-Native { & (Join-Path $build 'native-tests.exe') } 'The native tests failed.'
    $exe = Join-Path $out "AsmPerfect86-$version.exe"
    Copy-Item -LiteralPath (Join-Path $build 'asm86-native.exe') -Destination $exe -Force
    Write-Host ('Built {0} ({1:N1} MB)' -f $exe, ((Get-Item $exe).Length / 1MB))
}

# 3. The server first: if its build fails, the page doesn't offer a program newer than itself.
Write-Host "Updating the server ($Server)..."
Invoke-Native { ssh -o BatchMode=yes $Server '~/asmperfect/deploy/update-server.sh' } "Updating the server failed (ssh $Server ~/asmperfect/deploy/update-server.sh)."

# 4. Then the program people download.
if (-not $NoExe) {
    & (Join-Path $PSScriptRoot 'publish.ps1') -File $exe -To "${Server}:$downloads" -Port $port
}
Write-Host "Released AsmPerfect 86 $version."
