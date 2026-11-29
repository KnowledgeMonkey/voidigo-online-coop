#Requires -Version 7.2
[CmdletBinding()]
param(
    [Parameter(Mandatory)]
    [string] $GamePath,

    [string] $PreviewPath = (Join-Path $PSScriptRoot '.preview/Voidigo'),

    [string] $BridgePath,

    [switch] $IsolatedProfile,

    [switch] $CheckOnly
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$appId = '1304680'
$buildId = '12315348'
$vanillaHash = '2459C26A501CD874ED8D015D671FA96A7E40DAC8F97EE7B4A4DC2A1965F00C6D'
$assetHash = '713D6FD12960B52A36C1C04F5F40E008378536D4DC2CB8A86D503BFAFADF4743'
$roomConstantOffset = 0x03A6E0F8
[byte[]] $saveMenu = [BitConverter]::GetBytes([double] 1042)
[byte[]] $multiplayerMenu = [BitConverter]::GetBytes([double] 1046)
$menuInitOffset = 0x02D1B7A9
[byte[]] $menuInit = [Convert]::FromHexString('893C24E8DFBD800084C08B7D0C8D5C24187558')
# Initialize the missing global to false, then run the existing menu initialization.
[byte[]] $initializeMenuFlag = [Convert]::FromHexString('31C089470C89078947048B7D0C8D5C24189090')
[byte[]] $falseResult = [Convert]::FromHexString('31C0909090')

function Update-Bytes {
    param([IO.FileStream] $Stream, [long] $Offset, [byte[]] $Expected, [byte[]] $Replacement)

    if ($Expected.Length -ne $Replacement.Length) {
        throw 'A preview replacement has an invalid length.'
    }
    $Stream.Position = $Offset
    [byte[]] $original = [byte[]]::new($Expected.Length)
    $read = $Stream.Read($original, 0, $original.Length)
    if ($read -ne $Expected.Length -or [Convert]::ToHexString($original) -ne [Convert]::ToHexString($Expected)) {
        throw ('Unexpected bytes at file offset 0x{0:X8}.' -f $Offset)
    }
    $Stream.Position = $Offset
    $Stream.Write($Replacement, 0, $Replacement.Length)
}

function Get-ValidatedGame {
    param([string] $Path)

    $source = Get-Item -LiteralPath $Path
    if (!$source.PSIsContainer) {
        throw 'GamePath must be the Voidigo installation directory.'
    }

    $exe = Join-Path $source.FullName 'voidigo.exe'
    foreach ($file in @('voidigo.exe', 'data.win', 'steam_api.dll', 'Steamworks.gml.dll', 'steam_appid.txt')) {
        if (!(Test-Path -LiteralPath (Join-Path $source.FullName $file) -PathType Leaf)) {
            throw "The Voidigo installation is missing $file."
        }
    }
    if ((Get-Content -LiteralPath (Join-Path $source.FullName 'steam_appid.txt') -Raw).Trim() -ne $appId) {
        throw "The Steam app ID must be $appId."
    }

    $hash = (Get-FileHash -LiteralPath $exe -Algorithm SHA256).Hash
    if ($hash -ne $vanillaHash) {
        throw "Unsupported voidigo.exe. This preview requires the original Windows executable from Steam build $buildId."
    }
    if ((Get-FileHash -LiteralPath (Join-Path $source.FullName 'data.win') -Algorithm SHA256).Hash -ne $assetHash) {
        throw "Unsupported data.win. This preview requires the original game data from Steam build $buildId."
    }
    return $source.FullName
}

function Assert-PlainDirectoryPath {
    param([string] $Path)

    for ($directory = [IO.DirectoryInfo]::new($Path); $null -ne $directory; $directory = $directory.Parent) {
        if ($directory.Exists -and ($directory.Attributes -band [IO.FileAttributes]::ReparsePoint) -ne 0) {
            throw 'Use paths with no symlinks or junctions in their directory components.'
        }
    }
}

$sourcePath = Get-ValidatedGame $GamePath
if ($CheckOnly) {
    Write-Output "Validated Windows x86 executable and game data for Steam build $buildId."
    return
}

$bridge = $null
if ($BridgePath) {
    $bridge = Get-Item -LiteralPath $BridgePath
    if ($bridge.PSIsContainer -or $bridge.Extension -ne '.dll') {
        throw 'BridgePath must point to the built GMonitor.dll.'
    }
}

$destination = [IO.Path]::GetFullPath($PreviewPath)
Assert-PlainDirectoryPath $sourcePath
Assert-PlainDirectoryPath $destination
$sourceRoot = $sourcePath.TrimEnd([IO.Path]::DirectorySeparatorChar) + [IO.Path]::DirectorySeparatorChar
if ($destination.Equals($sourcePath, [StringComparison]::OrdinalIgnoreCase) -or
    $destination.StartsWith($sourceRoot, [StringComparison]::OrdinalIgnoreCase)) {
    throw 'Choose a preview directory outside the original installation.'
}
if (Test-Path -LiteralPath $destination) {
    throw 'The preview directory already exists. Choose a new PreviewPath.'
}

$parent = Split-Path -Path $destination -Parent
New-Item -ItemType Directory -Path $parent -Force | Out-Null
$stage = Join-Path $parent ('.voidigo-preview-' + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $stage | Out-Null
try {
    foreach ($item in Get-ChildItem -LiteralPath $sourcePath -Force) {
        if ($item.Name -in @('voidigo-output.txt', 'voidigo.exp', 'voidigo.lib')) {
            continue
        }
        Copy-Item -LiteralPath $item.FullName -Destination $stage -Recurse
    }

    $copy = Join-Path $stage 'voidigo.exe'
    if ((Get-FileHash -LiteralPath $copy -Algorithm SHA256).Hash -ne $vanillaHash) {
        throw 'The executable changed while it was being copied.'
    }
    if ((Get-FileHash -LiteralPath (Join-Path $stage 'data.win') -Algorithm SHA256).Hash -ne $assetHash) {
        throw 'The game data changed while it was being copied.'
    }
    $stream = [IO.File]::Open($copy, [IO.FileMode]::Open, [IO.FileAccess]::ReadWrite, [IO.FileShare]::None)
    try {
        Update-Bytes $stream $roomConstantOffset $saveMenu $multiplayerMenu
        Update-Bytes $stream $menuInitOffset $menuInit $initializeMenuFlag
        # The retired connection checks have unset values in the shipped build.
        Update-Bytes $stream 0x02D1BDC3 ([Convert]::FromHexString('E8C8B78000')) $falseResult
        Update-Bytes $stream 0x02D1BE5E ([Convert]::FromHexString('E82DB78000')) $falseResult
    }
    finally {
        $stream.Dispose()
    }
    if ($bridge) {
        Copy-Item -LiteralPath $bridge.FullName -Destination (Join-Path $stage 'GMonitor.dll') -Force
    }
    if ($IsolatedProfile) {
        # GEN8's filename/internal name and display name are separate STRG entries.
        $data = [IO.File]::Open((Join-Path $stage 'data.win'), [IO.FileMode]::Open, [IO.FileAccess]::ReadWrite, [IO.FileShare]::None)
        try {
            Update-Bytes $data 0x01A7C954 ([Text.Encoding]::ASCII.GetBytes('voidigo')) ([Text.Encoding]::ASCII.GetBytes('vdgcdev'))
            Update-Bytes $data 0x01A7C96C ([Text.Encoding]::ASCII.GetBytes('Voidigo')) ([Text.Encoding]::ASCII.GetBytes('VdgcDev'))
        }
        finally {
            $data.Dispose()
        }
    }

    [IO.Directory]::Move($stage, $destination)
}
catch {
    # Keep any partial copy available for diagnosis.
    Write-Error -Message "Preview preparation stopped. Temporary directory: $stage" -ErrorAction Continue
    throw
}

Write-Output "Experimental menu preview created at $destination."
