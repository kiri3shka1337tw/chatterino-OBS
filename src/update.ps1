# Embedded in the DLL. Only the installed updater runs; no scripts are extracted from a release.
param([int]$ObsPid,[string]$Current,[string]$StatusPath)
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

# The two installed files cannot be replaced as one filesystem operation.
# Publish a durable journal only after both old and new copies are complete.
function Get-DockHash([string]$Path) {
    if(![IO.File]::Exists($Path)){return ''}
    (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant()
}

function Write-DockDurable([string]$Path,[byte[]]$Bytes) {
    $stream=[IO.FileStream]::new($Path,[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,
        [IO.FileShare]::None,4096,[IO.FileOptions]::WriteThrough)
    try { $stream.Write($Bytes,0,$Bytes.Length); $stream.Flush($true) }
    finally { $stream.Dispose() }
}

function Assert-DockNotLink([string[]]$Paths) {
    foreach($path in $Paths){
        if((Test-Path -LiteralPath $path) -and ((Get-Item -Force -LiteralPath $path).Attributes -band [IO.FileAttributes]::ReparsePoint)){
            throw 'Unexpected link in installation path'
        }
    }
}

function Get-DockTransactionPaths([string]$Base,[string]$Id) {
    if($Id -cnotmatch '\A\d{8}-\d{6}-[0-9a-f]{32}\z'){throw 'Invalid update journal ID'}
    $name='chatterino-plus-dock'
    $dst=$Base+'\plugins\'+$name
    $backups=$Base+'\'+$name+'-backups'
    $dir=$backups+'\'+$Id
    $p=@{
        Journal=$backups+'\pending.json'; Dir=$dir
        Dll=$dst+'\'+$name+'.dll'; Json=$dst+'\data\manifest.json'
        OldDll=$dir+'\'+$name+'.dll'; OldJson=$dir+'\data\manifest.json'
        NewDll=$dir+'\new.dll.tmp'; NewJson=$dir+'\new.json.tmp'
        RollbackDll=$dir+'\rollback.dll.tmp'; RollbackJson=$dir+'\rollback.json.tmp'
        JournalTemp=$dir+'\journal.tmp'
    }
    Assert-DockNotLink (@($Base,($Base+'\plugins'),$dst,($dst+'\data'),$backups,($dir+'\data'))+@($p.Values))
    return $p
}

function Remove-DockStaging($Paths) {
    foreach($key in 'NewDll','NewJson','RollbackDll','RollbackJson','JournalTemp'){
        [IO.File]::Delete($Paths[$key])
    }
}

function Start-DockTransaction([string]$Base,[byte[]]$Binary,[byte[]]$Json) {
    $id=(Get-Date -Format yyyyMMdd-HHmmss)+'-'+[guid]::NewGuid().ToString('N')
    $p=Get-DockTransactionPaths $Base $id
    if([IO.File]::Exists($p.Journal)){throw 'An update must be recovered before another replacement'}
    [void][IO.Directory]::CreateDirectory($p.Dir+'\data')
    try {
        Write-DockDurable $p.OldDll ([IO.File]::ReadAllBytes($p.Dll))
        Write-DockDurable $p.OldJson ([IO.File]::ReadAllBytes($p.Json))
        Write-DockDurable $p.NewDll $Binary
        Write-DockDurable $p.NewJson $Json
        $j=@{ id=$id; oldDll=(Get-DockHash $p.OldDll); oldJson=(Get-DockHash $p.OldJson)
              newDll=(Get-DockHash $p.NewDll); newJson=(Get-DockHash $p.NewJson) }
        if((Get-DockHash $p.Dll) -cne $j.oldDll -or (Get-DockHash $p.Json) -cne $j.oldJson){
            throw 'Installation changed while making a backup'
        }
        Write-DockDurable $p.JournalTemp ([Text.Encoding]::UTF8.GetBytes(($j | ConvertTo-Json -Compress)))
        [IO.File]::Move($p.JournalTemp,$p.Journal)
        return $p
    } catch { Remove-DockStaging $p; throw }
}

function Repair-DockTransaction([string]$Base) {
    $journal=$Base+'\chatterino-plus-dock-backups\pending.json'
    Assert-DockNotLink @($Base,($Base+'\chatterino-plus-dock-backups'),$journal)
    if(![IO.File]::Exists($journal)){return}
    $j=[IO.File]::ReadAllText($journal) | ConvertFrom-Json
    $p=Get-DockTransactionPaths $Base $j.id
    foreach($value in $j.oldDll,$j.oldJson,$j.newDll,$j.newJson){
        if($value -cnotmatch '\A[0-9a-f]{64}\z'){throw 'Invalid update journal hash'}
    }
    $dll=Get-DockHash $p.Dll
    $json=Get-DockHash $p.Json
    if($dll -cnotin @('',$j.oldDll,$j.newDll) -or $json -cnotin @('',$j.oldJson,$j.newJson)){
        throw 'Installation does not match the journal; manual recovery required'
    }
    # If both replacements completed, keep the fully installed new pair.
    if($dll -ceq $j.newDll -and $json -ceq $j.newJson){
        Remove-DockStaging $p
        [IO.File]::Delete($p.Journal)
        return 'Recovered completed update'
    }
    # Verify both backups before touching either installed file.
    if((Get-DockHash $p.OldDll) -cne $j.oldDll -or (Get-DockHash $p.OldJson) -cne $j.oldJson){
        throw 'Backup does not match the journal; manual recovery required'
    }
    # Roll back only changed files; an interrupted rollback is itself recoverable.
    if($dll -cne $j.oldDll){
        [IO.File]::Delete($p.RollbackDll)
        Write-DockDurable $p.RollbackDll ([IO.File]::ReadAllBytes($p.OldDll))
        if([IO.File]::Exists($p.Dll)){[IO.File]::Replace($p.RollbackDll,$p.Dll,[NullString]::Value)}
        else{[IO.File]::Move($p.RollbackDll,$p.Dll)}
    }
    if($json -cne $j.oldJson){
        [IO.File]::Delete($p.RollbackJson)
        Write-DockDurable $p.RollbackJson ([IO.File]::ReadAllBytes($p.OldJson))
        if([IO.File]::Exists($p.Json)){[IO.File]::Replace($p.RollbackJson,$p.Json,[NullString]::Value)}
        else{[IO.File]::Move($p.RollbackJson,$p.Json)}
    }
    if((Get-DockHash $p.Dll) -cne $j.oldDll -or (Get-DockHash $p.Json) -cne $j.oldJson){
        throw 'Rollback verification failed; journal retained'
    }
    Remove-DockStaging $p
    [IO.File]::Delete($p.Journal)
    return 'Recovered interrupted update (rolled back)'
}

function Complete-DockTransaction([string]$Base,$Paths) {
    try {
        if(Get-Process obs64,obs32 -ErrorAction SilentlyContinue){throw 'OBS restarted before replacement'}
        [IO.File]::Replace($Paths.NewDll,$Paths.Dll,[NullString]::Value)
        [IO.File]::Replace($Paths.NewJson,$Paths.Json,[NullString]::Value)
    } catch {
        # The journal is retained if rollback also fails. The next updater run
        # repairs it before checking installed manifest/version consistency.
        $originalError=$_
        $null=Repair-DockTransaction $Base
        throw $originalError
    }
    $result=Repair-DockTransaction $Base
    if($result -cne 'Recovered completed update'){throw 'Update did not commit'}
}

function Write-DockStatus([string]$StatusPath,[string]$Message) {
    if(!$StatusPath){return}
    $message=($Message -replace '[\r\n\x00-\x1f]+',' ').Trim()
    if($message.Length -gt 1000){$message=$message.Substring(0,1000)}
    $tmp=$StatusPath+'.'+[guid]::NewGuid().ToString('N')+'.tmp'
    try {
        $line=(Get-Date -Format o)+' ['+$Current+'] '+$message
        Write-DockDurable $tmp ([Text.Encoding]::UTF8.GetBytes($line))
        if([IO.File]::Exists($StatusPath)){[IO.File]::Replace($tmp,$StatusPath,[NullString]::Value)}
        else{[IO.File]::Move($tmp,$StatusPath)}
    } finally { [IO.File]::Delete($tmp) }
}

function Invoke-DockUpdate([string]$Base,[version]$Installed) {
    $repo='kiri3shka1337tw/chatterino-OBS'
    $name='chatterino-plus-dock'
    $dst=$Base+'\plugins\'+$name
    $backups=$Base+'\'+$name+'-backups'
    $dll=$dst+'\'+$name+'.dll'
    $manifest=$dst+'\data\manifest.json'
    Assert-DockNotLink @($Base,($Base+'\plugins'),$dst,($dst+'\data'),$dll,$manifest,$backups)
    if(Get-Process obs64,obs32 -ErrorAction SilentlyContinue){return 'Skipped: OBS is running'}
    $recovery=Repair-DockTransaction $Base
    if($recovery){return $recovery}
    $currentManifest=[IO.File]::ReadAllText($manifest) | ConvertFrom-Json
    if($currentManifest.id -cne 'local.chatterino-plus-dock' -or $currentManifest.version -cne $Installed.ToString() -or
       $currentManifest.os_arch -cne 'windows-x64' -or ![IO.File]::Exists($dll)){return 'Skipped: DLL and installed manifest do not match'}
    # https://docs.github.com/en/rest/releases/releases#get-the-latest-release
    $metadata=Get-DockBytes ('https://api.github.com/repos/'+$repo+'/releases/latest') 1MB
    $release=[Text.Encoding]::UTF8.GetString($metadata) | ConvertFrom-Json
    if($release.draft -ne $false -or $release.prerelease -ne $false -or
       $release.tag_name -cnotmatch '\Av(\d+\.\d+\.\d+)\z'){return 'Skipped: no stable release'}
    $version=$Matches[1]
    if([version]$version -le $Installed){return 'Already up to date'}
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
    if(Get-Process obs64,obs32 -ErrorAction SilentlyContinue){return 'Skipped: OBS restarted'}
    if(([IO.File]::ReadAllText($manifest) | ConvertFrom-Json).version -cne $Installed.ToString()){return 'Skipped: installation changed'}
    $p=Start-DockTransaction $Base $binary $json
    Complete-DockTransaction $Base $p
    return ('Installed '+$version)
}

if($ObsPid){
    $guard=$null
    $locked=$false
    $result='Skipped'
    try {
        $obs=Get-Process -Id $ObsPid -ErrorAction SilentlyContinue
        if($obs -and ($obs.ProcessName -notin 'obs64','obs32' -or !$obs.WaitForExit(60000))){
            $result='Skipped: OBS did not exit'; return
        }
        if(Get-Process obs64,obs32 -ErrorAction SilentlyContinue){$result='Skipped: OBS is running'; return}
        $base=[Environment]::GetFolderPath('CommonApplicationData')+'\obs-studio'
        # Share the mutex with the manual installer and uninstaller.
        $guard=[Threading.Mutex]::new($false,'Global\ChatterinoPlusDockUpdate')
        try { $locked=$guard.WaitOne(0) }
        catch [Threading.AbandonedMutexException] { $locked=$true }
        if(!$locked){$result='Skipped: another installer or updater is running'; return}
        $result=Invoke-DockUpdate $base $Current
    } catch {
        $result='Failed: '+$_.Exception.Message
        try {
            if($base -and [IO.File]::Exists($base+'\chatterino-plus-dock-backups\pending.json')){
                $result+='; recovery pending'
            }
        } catch { }
    } finally {
        if($locked){$guard.ReleaseMutex()}
        if($guard){$guard.Dispose()}
        try { Write-DockStatus $StatusPath $result } catch { }
    }
}
