# Uploads a file the server hands out (an installer or a zip) into the downloads folder of the
# server's data, over ssh: copied as .part, then renamed (nobody downloads half a file), keeping
# the newest 3 of the same kind; then asks the server what it offers now. The server's web page
# and /download always offer the newest version there, without a restart.
#
# deploy\release.ps1 runs this; it also works on its own for a file already built:
#   deploy\publish.ps1 -File artifacts\AsmPerfect86-0.130.exe -To user@host:/srv/asmperfect/downloads -Port 8075
#
# Needs OpenSSH (built into Windows) and ssh key login to the server (no password prompt).
# The same file is in every family app's repo. Windows PowerShell 5.1 reads scripts without a BOM
# as ANSI: keep this file ASCII-only.

param(
    [Parameter(Mandatory = $true)][string]$File,
    [Parameter(Mandatory = $true)][string]$To,
    [int]$Port = 0
)

$ErrorActionPreference = 'Stop'
$item = Get-Item $File
$name = $item.Name

# user@host:/path -> the ssh target and the folder on the server.
$split = $To.IndexOf(':')
if ($split -lt 1) { throw "-To should look like user@host:/srv/<app>/downloads (got '$To')." }
$target = $To.Substring(0, $split)
$folder = $To.Substring($split + 1).TrimEnd('/')

# Its kind is the name without the version: GuessTheSongSetup-0.1.2.exe -> GuessTheSongSetup-*.exe
if ($name -notmatch '^(.+?)-\d+(\.\d+)+(\.[A-Za-z0-9]+)$') { throw "$name isn't named <name>-<version>.<extension>." }
$kind = "$($Matches[1])-*$($Matches[3])"

Write-Host ("Uploading {0} ({1:N0} MB) to {2}:{3}" -f $name, ($item.Length / 1MB), $target, $folder)
ssh $target "mkdir -p '$folder'"
if ($LASTEXITCODE -ne 0) { throw "ssh $target failed (is key login set up?)." }
scp $item.FullName "${target}:$folder/.$name.part"
if ($LASTEXITCODE -ne 0) { throw 'scp failed.' }
ssh $target "cd '$folder' && mv -f '.$name.part' '$name' && chmod 644 '$name' && ls -1 $kind | sort -V | head -n -3 | xargs -r rm -f --"
if ($LASTEXITCODE -ne 0) { throw 'Renaming on the server failed.' }

if ($Port -le 0) { return }
$hostName = $target.Substring($target.IndexOf('@') + 1)
try {
    $release = Invoke-RestMethod "http://${hostName}:$Port/api/v1/app" -TimeoutSec 10
    Write-Host "The server now offers $($release.fileName) at http://${hostName}:$Port/download"
}
catch {
    Write-Warning "Uploaded, but http://${hostName}:$Port/api/v1/app didn't answer: $($_.Exception.Message) (a server from before downloads has no page for it yet)."
}
