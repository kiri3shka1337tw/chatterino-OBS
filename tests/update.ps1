param([Parameter(Mandatory)][string]$Archive)
$ErrorActionPreference='Stop'
Add-Type -AssemblyName System.IO.Compression,System.IO.Compression.FileSystem
. "$PSScriptRoot\..\src\update.ps1"
$zip=[IO.File]::ReadAllBytes($Archive)
$file=[IO.Path]::GetFileName($Archive)
if($file -cnotmatch '^chatterino-plus-dock-(\d+\.\d+\.\d+)-release\.zip$'){throw 'Expected release ZIP'}
$version=$Matches[1]
$repo='kiri3shka1337tw/chatterino-OBS'
$url="https://github.com/$repo/releases/download/v$version/$file"
$asset=@{name=$file;size=$zip.Length;digest='sha256:'+(Get-FileHash -LiteralPath $Archive).Hash.ToLowerInvariant();state='uploaded';browser_download_url=$url}
$release=@{tag_name="v$version";draft=$false;prerelease=$false;assets=@($asset)}
$root=Join-Path ([IO.Path]::GetTempPath()) ('Dock update '+[guid]::NewGuid())
$dir="$root\plugins\chatterino-plus-dock"
$dll="$dir\chatterino-plus-dock.dll"
$json="$dir\data\manifest.json"
$old='{"id":"local.chatterino-plus-dock","os_arch":"windows-x64","version":"0.0.1"}'
$script:downloads=0
function Get-DockBytes($Url,$Limit) {
    if($Url -ceq "https://api.github.com/repos/$repo/releases/latest"){
        return ,([Text.Encoding]::UTF8.GetBytes(($release | ConvertTo-Json -Depth 5)))
    }
    if($Url -cne $script:url){throw 'Unexpected request'}
    $script:downloads++
    return ,$zip
}
function Check-Old {
    if([IO.File]::ReadAllText($dll) -ne 'old DLL' -or [IO.File]::ReadAllText($json) -ne $old){
        throw 'Previous installation changed'
    }
    if(Get-ChildItem -LiteralPath $root -File -Recurse | Where-Object Extension -in '.zip','.tmp'){
        throw 'Download or staging file left after rejected update'
    }
}
function Reject-Update {
    $failed=$false
    try { Invoke-DockUpdate $root '0.0.1' } catch { $failed=$true }
    if(!$failed){throw 'Invalid update accepted'}
    Check-Old
}
try {
    [void][IO.Directory]::CreateDirectory("$dir\data")
    [IO.File]::WriteAllText($dll,'old DLL')
    [IO.File]::WriteAllText($json,$old)
    foreach($flag in 'draft','prerelease'){
        $release[$flag]=$true
        Invoke-DockUpdate $root '0.0.1'
        $release[$flag]=$false
    }
    foreach($tag in 'v0.0.1','v0.0.0','v0.0.2-rc.1'){
        $release.tag_name=$tag
        Invoke-DockUpdate $root '0.0.1'
    }
    if($script:downloads){throw 'Unexpected download of draft, prerelease or downgrade'}
    $release.tag_name="v$version"
    $asset.browser_download_url='https://invalid.example/file'
    Reject-Update
    if($script:downloads){throw 'Untrusted URL requested'}
    $asset.browser_download_url=$url
    $digest=$asset.digest
    $asset.digest='sha256:'+('0'*64)
    Reject-Update
    # Even a correctly hashed archive must contain a Windows x64 DLL.
    $original=$zip
    $buffer=[IO.MemoryStream]::new()
    $buffer.Write($zip,0,$zip.Length)
    $fixture=[IO.Compression.ZipArchive]::new($buffer,'Update',$true)
    try {
        $entry=$fixture.GetEntry('chatterino-plus-dock/plugin/chatterino-plus-dock/chatterino-plus-dock.dll')
        $stream=$entry.Open()
        try {
            $stream.Position=60
            $pe=[IO.BinaryReader]::new($stream).ReadInt32()
            $stream.Position=$pe+23
            $stream.WriteByte(0)
        } finally { $stream.Dispose() }
    } finally { $fixture.Dispose() }
    $zip=$buffer.ToArray()
    $buffer.Position=0
    $asset.digest='sha256:'+(Get-FileHash -InputStream $buffer).Hash.ToLowerInvariant()
    $buffer.Dispose()
    $asset.size=$zip.Length
    Reject-Update
    $zip=$original
    $asset.size=$zip.Length
    $asset.digest=$digest
    $lock=[IO.File]::Open($json,'Open','Read','Read')
    try { Reject-Update } finally { $lock.Dispose() }
    if(!(Get-ChildItem "$root\chatterino-plus-dock-backups" -Recurse -Filter 'chatterino-plus-dock.dll')){
        throw 'Rollback was not exercised'
    }
    Invoke-DockUpdate $root '0.0.1'
    if(([IO.File]::ReadAllText($json)|ConvertFrom-Json).version -ne $version){throw 'Wrong target version'}
    $archiveStream=[IO.Compression.ZipFile]::OpenRead($Archive)
    try {
        $entry=$archiveStream.GetEntry('chatterino-plus-dock/plugin/chatterino-plus-dock/chatterino-plus-dock.dll')
        $stream=$entry.Open()
        try { $expected=(Get-FileHash -InputStream $stream).Hash } finally { $stream.Dispose() }
    } finally { $archiveStream.Dispose() }
    if((Get-FileHash $dll).Hash -ne $expected){throw 'Installed DLL does not match release'}
    $saved=Get-ChildItem "$root\chatterino-plus-dock-backups" -Recurse -Filter 'manifest.json'
    # Both the failed and the successful transaction preserve complete old pairs.
    if(@($saved).Count -ne 2){throw 'Missing full backups'}
    foreach($entry in $saved){
        if([IO.File]::ReadAllText($entry.FullName) -ne $old -or
           [IO.File]::ReadAllText($entry.Directory.Parent.FullName+'\chatterino-plus-dock.dll') -ne 'old DLL'){
            throw 'Invalid backup of the previous version'
        }
    }
    if(Test-Path -LiteralPath "$root\chatterino-plus-dock-backups\pending.json"){
        throw 'Completed update left a recovery journal'
    }
    if(@(Get-ChildItem -LiteralPath $dir -File -Recurse).Count -ne 2){throw 'Unexpected installed files'}
    if(Get-ChildItem -LiteralPath $root -File -Recurse | Where-Object Extension -in '.zip','.tmp'){
        throw 'Download or staging file left after installation'
    }
    $before=$script:downloads
    Invoke-DockUpdate $root $version
    if($before -ne $script:downloads){throw 'Same release downloaded again'}
    'PASS: stable releases only, URL, SHA-256, rollback, DLL and manifest, no repeated download'
} finally {
    if(Test-Path -LiteralPath $root){Remove-Item -LiteralPath $root -Recurse -Force}
}
