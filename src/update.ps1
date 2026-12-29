# Embedded in the DLL. Only the installed updater runs; no scripts are extracted from a release.
param([int]$ObsPid,[string]$Current)
$ErrorActionPreference='Stop'

function Get-DockBytes([uri]$Url,[int]$Limit) {
    Add-Type -AssemblyName System.Net.Http
    $handler=[Net.Http.HttpClientHandler]::new()
    $handler.AllowAutoRedirect=$false
    $handler.UseCookies=$false
    $client=[Net.Http.HttpClient]::new($handler)
    try {
        $client.Timeout=[TimeSpan]::FromSeconds(15)
        $client.MaxResponseContentBufferSize=$Limit
        $client.DefaultRequestHeaders.UserAgent.ParseAdd('Chatterino-Plus-Dock')
        # GitHub can redirect release downloads to its asset CDN.
        # https://docs.github.com/en/rest/releases/assets#get-a-release-asset
        if($Url.Host -eq 'api.github.com'){
            $client.DefaultRequestHeaders.Add('X-GitHub-Api-Version','2022-11-28')
            $client.DefaultRequestHeaders.Accept.ParseAdd('application/vnd.github+json')
        }
        for($i=0;$i -lt 3;$i++) {
            $response=$client.GetAsync($Url).GetAwaiter().GetResult()
            try {
                if([int]$response.StatusCode -eq 200){
                    return ,$response.Content.ReadAsByteArrayAsync().GetAwaiter().GetResult()
                }
                $next=$response.Headers.Location
                if([int]$response.StatusCode -notin 301,302,307,308 -or $Url.Host -eq 'api.github.com' -or
                   !$next.IsAbsoluteUri -or $next.Scheme -ne 'https' -or !$next.IsDefaultPort -or $next.UserInfo -or
                   $next.Host -notin 'release-assets.githubusercontent.com','objects.githubusercontent.com'){
                    throw 'Unexpected GitHub response'
                }
                $Url=$next
            } finally { $response.Dispose() }
        }
        throw 'Too many redirects'
    } finally { $client.Dispose() }
}

function Read-DockEntry($Zip,[string]$Name,[int]$Limit) {
    $entries=@($Zip.Entries | Where-Object FullName -CEQ ('chatterino-plus-dock/plugin/chatterino-plus-dock/'+$Name))
    if($entries.Count -ne 1 -or $entries[0].Length -lt 1 -or $entries[0].Length -gt $Limit){
        throw 'Invalid ZIP entry'
    }
    $reader=[IO.BinaryReader]::new($entries[0].Open())
    try {
        $bytes=$reader.ReadBytes($Limit+1)
        if(!$bytes.Length -or $bytes.Length -ne $entries[0].Length){throw 'Invalid entry size'}
        return ,$bytes
    } finally { $reader.Dispose() }
}

function Invoke-DockUpdate([string]$Base,[version]$Installed) {
    $repo='kiri3shka1337tw/chatterino-OBS'
    $name='chatterino-plus-dock'
    $dst=$Base+'\plugins\'+$name
    $backups=$Base+'\'+$name+'-backups'
    $dll=$dst+'\'+$name+'.dll'
    $manifest=$dst+'\data\manifest.json'
    foreach($path in $Base,($Base+'\plugins'),$dst,($dst+'\data'),$dll,$manifest,$backups){
        if((Test-Path -LiteralPath $path) -and ((Get-Item -Force -LiteralPath $path).Attributes -band [IO.FileAttributes]::ReparsePoint)){
            throw 'Unexpected link in installation path'
        }
    }
    $currentManifest=[IO.File]::ReadAllText($manifest) | ConvertFrom-Json
    if($currentManifest.id -cne 'local.chatterino-plus-dock' -or $currentManifest.version -cne $Installed.ToString() -or
       $currentManifest.os_arch -cne 'windows-x64' -or ![IO.File]::Exists($dll)){return}
    # https://docs.github.com/en/rest/releases/releases#get-the-latest-release
    $metadata=Get-DockBytes ('https://api.github.com/repos/'+$repo+'/releases/latest') 1MB
    $release=[Text.Encoding]::UTF8.GetString($metadata) | ConvertFrom-Json
    if($release.draft -ne $false -or $release.prerelease -ne $false -or
       $release.tag_name -cnotmatch '\Av(\d+\.\d+\.\d+)\z'){return}
    $version=$Matches[1]
    if([version]$version -le $Installed){return}
    $file=$name+'-'+$version+'-release.zip'
    $url='https://github.com/'+$repo+'/releases/download/v'+$version+'/'+$file
    $assets=@($release.assets | Where-Object name -CEQ $file)
    if($assets.Count -ne 1){throw 'Expected one Windows package'}
    $asset=$assets[0]
    if($asset.state -cne 'uploaded' -or $asset.browser_download_url -cne $url -or
       $asset.size -lt 1 -or $asset.size -gt 8MB -or $asset.digest -cnotmatch '\Asha256:[0-9a-f]{64}\z'){
        throw 'Invalid release metadata'
    }
    $payload=Get-DockBytes $url $asset.size
    $sha=[Security.Cryptography.SHA256]::Create()
    try { $hash=[BitConverter]::ToString($sha.ComputeHash($payload)).Replace('-','') } finally { $sha.Dispose() }
    if($payload.Length -ne $asset.size -or $asset.digest -ne ('sha256:'+$hash)){throw 'Invalid package digest'}
    Add-Type -AssemblyName System.IO.Compression
    $zip=[IO.Compression.ZipArchive]::new([IO.MemoryStream]::new($payload,$false))
    try {
        $json=Read-DockEntry $zip 'data/manifest.json' 32KB
        $binary=Read-DockEntry $zip ($name+'.dll') 8MB
    } finally { $zip.Dispose() }
    $m=[Text.Encoding]::UTF8.GetString($json).TrimStart([char]0xfeff) | ConvertFrom-Json
    if($binary.Length -lt 1024){throw 'Truncated plugin'}
    $pe=[BitConverter]::ToInt32($binary,60)
    if($m.id -cne $currentManifest.id -or $m.os_arch -cne 'windows-x64' -or $m.version -cne $version -or
       $pe -lt 64 -or $pe -gt $binary.Length-26 -or
       [BitConverter]::ToUInt16($binary,0) -ne 0x5a4d -or [BitConverter]::ToUInt32($binary,$pe) -ne 0x4550 -or
       [BitConverter]::ToUInt16($binary,$pe+4) -ne 0x8664 -or
       !([BitConverter]::ToUInt16($binary,$pe+22) -band 0x2000) -or [BitConverter]::ToUInt16($binary,$pe+24) -ne 0x20b -or
       ![Text.Encoding]::ASCII.GetString($binary).Contains($version+': native dock container registered.')){
        throw 'Plugin and release do not match'
    }
    if(Get-Process obs64,obs32 -ErrorAction SilentlyContinue){return}
    if(([IO.File]::ReadAllText($manifest) | ConvertFrom-Json).version -cne $Installed.ToString()){return}
    $backup=$backups+'\'+(Get-Date -Format yyyyMMdd-HHmmss)+'-'+[guid]::NewGuid().ToString('N')
    [void][IO.Directory]::CreateDirectory($backup+'\data')
    $old=$backup+'\'+$name+'.dll'
    $newDll=$backup+'\new.dll.tmp'
    $newJson=$backup+'\new.json.tmp'
    try {
        [IO.File]::WriteAllBytes($newDll,$binary)
        [IO.File]::WriteAllBytes($newJson,$json)
        [IO.File]::Replace($newDll,$dll,$old)
        try { [IO.File]::Replace($newJson,$manifest,($backup+'\data\manifest.json')) }
        catch { [IO.File]::Copy($old,$dll,$true); throw }
    } finally {
        [IO.File]::Delete($newDll)
        [IO.File]::Delete($newJson)
    }
}

if($ObsPid){
    $obs=Get-Process -Id $ObsPid -ErrorAction SilentlyContinue
    if($obs -and ($obs.ProcessName -notin 'obs64','obs32' -or !$obs.WaitForExit(60000))){return}
    if(Get-Process obs64,obs32 -ErrorAction SilentlyContinue){return}
    $base=[Environment]::GetFolderPath('CommonApplicationData')+'\obs-studio'
    # Two OBS instances can finish shutting down at the same time.
    $created=$false
    $guard=[Threading.Mutex]::new($false,'Local\ChatterinoPlusDockUpdate',[ref]$created)
    try { if($created){Invoke-DockUpdate $base $Current} } finally { $guard.Dispose() }
}
