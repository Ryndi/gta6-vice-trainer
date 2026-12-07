param(
    [ValidateSet('Check','Install')][string]$Mode = 'Check',
    [string]$LarpMods,
    [string]$InstalledVersion,
    [string]$BackupRoot = (Join-Path ([Environment]::GetFolderPath('Desktop')) 'GTA VI Mod Yedekleri'),
    [switch]$WaitForExit,
    [int]$HostProcessId,
    [string]$StatusPath
)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
try {
    [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
} catch {}
$origin = 'https://github.com/Efeumut0/gta6-vice-trainer/releases'
$latestApi = 'https://api.github.com/repos/Efeumut0/gta6-vice-trainer/releases/latest'
$assets = @(
    'gta6-mod-sdk.dll',
    'PlayerVitals.dll',
    'gta6-mod-sdk/GTA6ViceTrainer.dll',
    'gta6-mod-sdk/menu_focus.exe'
)
$stateDir = Join-Path $env:LOCALAPPDATA 'GTA6ViceTrainer'
$journal = Join-Path $stateDir 'pending-update.json'
$mutex = [Threading.Mutex]::new($false, 'Local\GTA6ViceTrainer.ReleaseInstall')
$ownsMutex = $false
$previousVersion = ''
$nextVersion = ''

function Write-UpdateEvent([string]$Phase,[string]$From = '',[string]$To = '') {
    if ($StatusPath) {
        try { Add-Content -LiteralPath $StatusPath -Encoding ascii -Value "$Phase|$From|$To" }
        catch { Write-Warning 'Could not record update progress.' }
    }
}

function Get-RunningGame {
    $processes = @(Get-Process -Name 'game_scarlett_master' -ErrorAction SilentlyContinue)
    if ($HostProcessId -gt 0) {
        $processes += @(Get-Process -Id $HostProcessId -ErrorAction SilentlyContinue)
    }
    $processes | Sort-Object Id -Unique
}

function Assert-GameClosed {
    param([switch]$NoWait)
    $running = @(Get-RunningGame)
    if ($WaitForExit -and -not $NoWait -and $running.Count) {
        Write-Host 'Waiting for the game to close.'
        foreach ($process in $running) {
            try {
                if (-not $process.HasExited) { $process.WaitForExit() }
            } catch {}
        }
        $running = @(Get-RunningGame)
    }
    if ($running.Count) { throw 'Close the game before installing.' }
}

function Get-LatestTag {
    try {
        $latest = Invoke-RestMethod -UseBasicParsing -TimeoutSec 15 -Uri $latestApi -Headers @{
            'Cache-Control' = 'no-cache'
            'Pragma' = 'no-cache'
            'Accept' = 'application/vnd.github+json'
            'User-Agent' = 'GTA6ViceTrainer-Updater'
        }
        $tag = [string]$latest.tag_name
        if ($latest.draft -or $latest.prerelease -or $tag -notmatch '^v\d+\.\d+\.\d+$') {
            throw 'GitHub did not return a supported stable release tag.'
        }
        return $tag
    } catch {
        if ($_.Exception.Message -eq 'GitHub did not return a supported stable release tag.') { throw }
        $request = [Net.HttpWebRequest]::Create("$origin/latest")
        $request.Method = 'HEAD'
        $request.AllowAutoRedirect = $false
        $request.Timeout = 15000
        $request.UserAgent = 'GTA6ViceTrainer-Updater'
        $response = $request.GetResponse()
        try {
            $location = [string]$response.Headers['Location']
            if ($location -match '/releases/tag/(v\d+\.\d+\.\d+)$') {
                return $Matches[1]
            }
        } finally {
            $response.Close()
        }
        throw
    }
}

function Get-Sha256([string]$Path) {
    (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant()
}

function Replace-File([string]$TargetPath,[string]$SourcePath) {
    $swap = "$TargetPath.$([Guid]::NewGuid().ToString('N')).stage"
    try {
        [IO.File]::Copy($SourcePath,$swap)
        if ([IO.File]::Exists($TargetPath)) {
            [IO.File]::Replace($swap,$TargetPath,[NullString]::Value)
        } else {
            [IO.File]::Move($swap,$TargetPath)
        }
    } finally {
        if ([IO.File]::Exists($swap)) { [IO.File]::Delete($swap) }
    }
}

function Restore-Update($Record) {
    foreach ($row in @($Record.files)) {
        $target = Join-Path $row.root $row.path
        if ($row.had_file) {
            Replace-File $target (Join-Path $Record.backup $row.backup)
        } elseif ([IO.File]::Exists($target)) {
            [IO.File]::Delete($target)
        }
    }
    [IO.File]::Delete($journal)
}

Add-Type -AssemblyName System.IO.Compression.FileSystem
New-Item -ItemType Directory -Force -Path $stateDir | Out-Null
$scratch = Join-Path $stateDir ([Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $scratch | Out-Null
try {
    if ($Mode -eq 'Install') {
        try { $ownsMutex = $mutex.WaitOne(0) } catch [Threading.AbandonedMutexException] { $ownsMutex = $true }
        if (-not $ownsMutex) { throw 'An update is already running.' }
        if (Test-Path -LiteralPath $journal) {
            Assert-GameClosed
            Restore-Update ((Get-Content -Raw -LiteralPath $journal) | ConvertFrom-Json)
        }
    }
    $manifestPath = Join-Path $scratch 'manifest.json'
    $signaturePath = Join-Path $scratch 'manifest.sig'
    $tag = Get-LatestTag
    $assetsUrl = "$origin/download/$tag"
    Invoke-WebRequest -UseBasicParsing -TimeoutSec 15 -Uri "$assetsUrl/manifest.json" -OutFile $manifestPath
    Invoke-WebRequest -UseBasicParsing -TimeoutSec 15 -Uri "$assetsUrl/manifest.sig" -OutFile $signaturePath
    $rsa = [Security.Cryptography.RSACryptoServiceProvider]::new()
    try {
        $rsa.PersistKeyInCsp = $false
        $rsa.FromXmlString((Get-Content -Raw -LiteralPath (Join-Path $PSScriptRoot 'ReleasePublicKey.xml')))
        $oid = [Security.Cryptography.CryptoConfig]::MapNameToOID('SHA256')
        if (-not $rsa.VerifyData([IO.File]::ReadAllBytes($manifestPath),$oid,[IO.File]::ReadAllBytes($signaturePath))) {
            throw 'Release signature validation failed.'
        }
    } finally { $rsa.Dispose() }
    $manifest = (Get-Content -Raw -LiteralPath $manifestPath) | ConvertFrom-Json
    if ($manifest.schema -ne 1 -or $manifest.platform -ne 'windows-x64' -or $manifest.game_build -ne 1794606036 -or
        $manifest.version -notmatch '^\d+\.\d+\.\d+$') { throw 'Unsupported release manifest.' }
    $version = [version]$manifest.version
    if ("v$version" -cne $tag) { throw 'The signed manifest does not match the selected release tag.' }
    $nextVersion = $version.ToString()
    $expectedName = "GTA6ViceTrainer-v$version-win-x64.zip"
    if ($manifest.archive -cne $expectedName -or $manifest.url -cne "$origin/download/v$version/$expectedName" -or
        $manifest.size -le 0 -or $manifest.size -gt 50MB) { throw 'Invalid release asset.' }
    if (-not $InstalledVersion) {
        $InstalledVersion = (Get-Content -Raw -LiteralPath (Join-Path $PSScriptRoot 'VERSION.txt')).Trim()
    }
    $runningVersion = [version]$InstalledVersion
    $previousVersion = $runningVersion.ToString()
    if ($Mode -eq 'Check') {
        if ($version -gt [version]$InstalledVersion) {
            Write-UpdateEvent available $previousVersion $nextVersion
            Write-Output "Update available: $version (installed: $InstalledVersion)"
        } else {
            Write-UpdateEvent current $previousVersion $nextVersion
            Write-Output "Installed: $InstalledVersion. Latest verified release: $version."
        }
        return
    }
    $marker = 'gta6-mod-sdk/trainer-version.txt'
    $candidates = @((Join-Path $env:LOCALAPPDATA 'darner/mods'),(Join-Path $env:LOCALAPPDATA 'JustCity/mods'))
    if ($LarpMods) { $candidates += $LarpMods }
    $hostRoot = if ($HostProcessId -gt 0 -and $LarpMods -and (Test-Path -LiteralPath $LarpMods -PathType Container)) {
        (Resolve-Path -LiteralPath $LarpMods).Path
    }
    $roots = @($candidates | Where-Object {
        (Test-Path -LiteralPath (Join-Path $_ 'gta6-mod-sdk.dll') -PathType Leaf) -and
        (Test-Path -LiteralPath (Join-Path $_ 'gta6-mod-sdk/GTA6ViceTrainer.dll') -PathType Leaf) -and
        (Test-Path -LiteralPath (Join-Path $_ $marker) -PathType Leaf)
    } | ForEach-Object { (Resolve-Path -LiteralPath $_).Path } | Sort-Object -Unique)
    $installations = @(foreach ($root in $roots) {
        try {
            $old = ([string](Get-Content -Raw -LiteralPath (Join-Path $root $marker))).Trim()
        } catch {
            Write-Warning "Could not read the trainer version in $root"
            continue
        }
        $installed = $null
        if ($old -match '^\d+\.\d+\.\d+$' -and [version]::TryParse($old,[ref]$installed)) {
            if ($root -eq $hostRoot -and $runningVersion -gt $installed) { $installed = $runningVersion }
            @{ root=$root; version=$installed }
        }
    })
    if (-not $installations.Count) { throw 'No recognized trainer installation was found. For LARP supply -LarpMods.' }
    $targets = @($installations | Where-Object {
        $_.version -lt $version -or ($HostProcessId -eq 0 -and $_.version -eq $version)
    })
    if (-not $targets.Count) {
        Write-UpdateEvent current $previousVersion $nextVersion
        Write-Output "No installed trainer is older than the latest verified release: $version."
        return
    }
    $package = Join-Path $scratch 'release.zip'
    Write-UpdateEvent downloading $previousVersion $nextVersion
    Invoke-WebRequest -UseBasicParsing -TimeoutSec 120 -Uri $manifest.url -OutFile $package
    if ((Get-Item -LiteralPath $package).Length -ne $manifest.size -or (Get-Sha256 $package) -cne $manifest.sha256) {
        throw 'Release ZIP validation failed.'
    }
    foreach ($name in ('Update.ps1','ReleasePublicKey.xml','VERSION.txt')) {
        $path = "gta6-mod-sdk/updater/$name"
        if ($manifest.files.PSObject.Properties["mods/$path"]) { $assets += $path }
    }
    $zip = [IO.Compression.ZipFile]::OpenRead($package)
    try {
        foreach ($asset in $assets) {
            $name = "mods/$asset"
            $entry = $zip.GetEntry($name)
            if (-not $entry -or $entry.Length -le 0 -or $entry.Length -gt 30MB) { throw "Invalid entry: $name" }
            $target = Join-Path $scratch $asset
            New-Item -ItemType Directory -Force -Path (Split-Path $target) | Out-Null
            [IO.Compression.ZipFileExtensions]::ExtractToFile($entry,$target)
            $hash = $manifest.files.PSObject.Properties[$name]
            if (-not $hash -or (Get-Sha256 $target) -cne $hash.Value) { throw "Invalid file digest: $name" }
        }
    } finally { $zip.Dispose() }
    $history = 'gta6-mod-sdk/update-history.txt'
    Set-Content -LiteralPath (Join-Path $scratch $marker) -Encoding ascii -Value $version
    Write-UpdateEvent downloaded $previousVersion $nextVersion
    Assert-GameClosed
    $backup = Join-Path $BackupRoot ("GTA6ViceTrainer-before-" + (Get-Date -Format 'yyyy-MM-dd_HH-mm-ss_fff'))
    New-Item -ItemType Directory -Path $backup -Force | Out-Null
    $record = @{ backup=$backup; files=@() }
    foreach ($installation in $targets) {
        $root = $installation.root
        $operations = $assets + $marker + 'gta6-mod-sdk/CheatMenuMod.dll'
        if ($installation.version -lt $version) { $operations += $history }
        foreach ($name in $operations) {
            $target = Join-Path $root $name
            $backupName = "$($record.files.Count).bak"
            $exists = [IO.File]::Exists($target)
            if ($exists) { [IO.File]::Copy($target,(Join-Path $backup $backupName)) }
            $row = @{ root=$root; path=$name; backup=$backupName; had_file=$exists }
            if ($name -eq $history) {
                $row.source = "$backupName.history"
                Set-Content -LiteralPath (Join-Path $scratch $row.source) -Encoding ascii -Value "installed|$($installation.version)|$version"
            }
            $record.files += $row
        }
    }
    $recordJson = $record | ConvertTo-Json -Depth 5
    Set-Content -LiteralPath (Join-Path $backup 'restore.json') -Value $recordJson -Encoding UTF8
    $stagedJournal = "$journal.stage"
    Set-Content -LiteralPath $stagedJournal -Value $recordJson -Encoding UTF8
    [IO.File]::Move($stagedJournal,$journal)
    try {
        foreach ($row in $record.files) {
            Assert-GameClosed -NoWait
            $target = Join-Path $row.root $row.path
            $sourceName = if ($row.source) { $row.source } else { $row.path }
            $source = Join-Path $scratch $sourceName
            if ($row.path -eq 'gta6-mod-sdk/CheatMenuMod.dll') {
                if ([IO.File]::Exists($target)) { [IO.File]::Delete($target) }
                continue
            }
            New-Item -ItemType Directory -Force -Path (Split-Path $target) | Out-Null
            Replace-File $target $source
            if ((Get-Sha256 $target) -cne (Get-Sha256 $source)) { throw "Could not verify $target" }
        }
        [IO.File]::Delete($journal)
        Write-UpdateEvent installed $previousVersion $nextVersion
        Write-Output "Installed $version. Backup: $backup"
    } catch {
        Restore-Update $record
        throw
    }
} catch {
    try {
        $errorLog = Join-Path $PSScriptRoot 'last-error.txt'
        Set-Content -LiteralPath $errorLog -Encoding UTF8 -Value ("$(Get-Date -Format 'o') | $($_.Exception.Message)")
    } catch {}
    Write-UpdateEvent failed $previousVersion $nextVersion
    throw
} finally {
    if ($ownsMutex) { $mutex.ReleaseMutex() }
    $mutex.Dispose()
    [IO.Directory]::Delete($scratch,$true)
}
