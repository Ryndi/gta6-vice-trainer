$ErrorActionPreference = 'Stop'
$script = Join-Path $PSScriptRoot 'release.ps1'
$root = Join-Path ([IO.Path]::GetTempPath()) ("trainer-release-test-" + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $root | Out-Null

function Invoke-TestGit {
    git @args
    if ($LASTEXITCODE) { throw "Git fixture failed: $args" }
}

function gh {
    $global:LASTEXITCODE = 0
    if ($args[0] -eq 'api') {
        if ($args[1] -ne 'repos/fixture/repo/releases' -or $args[4] -notlike '*v1.2.3*') {
            throw "Unexpected release lookup: $args"
        }
        if ($releaseTestState.draft) { 'true' }
        elseif ($releaseTestState.published) { 'false' }
        return
    }
    if ($args[0] -ne 'release' -or $args[2] -ne 'v1.2.3') { throw "Unexpected release command: $args" }
    switch ($args[1]) {
        create {
            if ($args -notcontains '--draft' -or $args -notcontains '--verify-tag') { throw 'Release bypassed draft staging' }
            $releaseTestState.draft = $true
            $global:LASTEXITCODE = 1 # Simulate an interruption while the draft uploads its initial assets.
        }
        upload {
            if (-not $releaseTestState.draft -or $args -notcontains '--clobber') { throw 'Release did not repair the draft' }
            foreach ($asset in $fixtureAssets) {
                if ($args -notcontains $asset) { throw "Recovery omitted $asset" }
            }
            $releaseTestState.assetsUpdated = $true
        }
        download {
            if (-not $releaseTestState.assetsUpdated) { throw 'Release was verified before completing its assets' }
            $destination = $args[[Array]::IndexOf($args,'--dir') + 1]
            Copy-Item -LiteralPath $fixtureAssets -Destination $destination
            if ($releaseTestState.corruptDownload) {
                Add-Content -LiteralPath (Join-Path $destination 'manifest.sig') -Value 'corrupt'
            }
            $releaseTestState.verified = -not $releaseTestState.corruptDownload
        }
        edit {
            if (-not $releaseTestState.verified -or -not $releaseTestState.draft) { throw 'Release became visible before verification' }
            $releaseTestState.draft = $false
            $releaseTestState.published = $true
        }
        default { throw "Unexpected release command: $args" }
    }
}

Push-Location $root
try {
    Invoke-TestGit init -q -b main
    Invoke-TestGit config user.name 'Release fixture'
    Invoke-TestGit config user.email 'fixture@example.invalid'
    Set-Content -LiteralPath VERSION.txt -Value '1.2.2' -NoNewline
    Invoke-TestGit add VERSION.txt
    Invoke-TestGit commit -qm initial
    $dispatch = Invoke-TestGit rev-parse HEAD
    Set-Content -LiteralPath VERSION.txt -Value '1.2.3' -NoNewline
    Invoke-TestGit commit -qam 'Release v1.2.3'
    $releaseCommit = Invoke-TestGit rev-parse HEAD
    Invoke-TestGit tag v1.2.3
    Invoke-TestGit update-ref refs/remotes/origin/main $releaseCommit
    New-Item -ItemType Directory -Path dist | Out-Null
    $fixtureAssets = @('dist/GTA6ViceTrainer-v1.2.3-win-x64.zip','dist/manifest.json','dist/manifest.sig')
    foreach ($asset in $fixtureAssets) { Set-Content -LiteralPath $asset -Value $asset }
    $releaseTestState = @{ draft=$false; published=$false; assetsUpdated=$false; verified=$false; corruptDownload=$false }

    $selected = & $script -Action Select -Repository fixture/repo -DispatchCommit $dispatch
    if ($selected.Mode -ne 'resume' -or $selected.Tag -ne 'v1.2.3') {
        throw 'The existing tag without a release was skipped'
    }
    try {
        & $script -Action Publish -Repository fixture/repo -Tag v1.2.3
        throw 'Release publication succeeded despite the failed upload'
    } catch {
        if ($_.Exception.Message -notlike 'GitHub release create failed*') { throw }
    }
    if (-not $releaseTestState.draft -or $releaseTestState.published) { throw 'Interrupted upload did not leave a private draft' }

    # Model a later dispatch with unrelated work on main. Recover from the tagged release commit.
    Set-Content -LiteralPath README.md -Value 'Unreleased change.' -NoNewline
    Invoke-TestGit add README.md
    Invoke-TestGit commit -qm 'Later work'
    Invoke-TestGit update-ref refs/remotes/origin/main HEAD
    $selected = & $script -Action Select -Repository fixture/repo -DispatchCommit (Invoke-TestGit rev-parse HEAD)
    if ($selected.Mode -ne 'resume' -or $selected.Tag -ne 'v1.2.3' -or (Invoke-TestGit rev-parse HEAD) -ne $releaseCommit) {
        throw 'Release recovery did not reuse the interrupted version and tagged source'
    }

    $releaseTestState.corruptDownload = $true
    try {
        & $script -Action Publish -Repository fixture/repo -Tag $selected.Tag
        throw 'Release publication succeeded with a corrupt uploaded asset'
    } catch {
        if ($_.Exception.Message -notlike 'Uploaded release asset differs*') { throw }
    }
    $releaseTestState.corruptDownload = $false
    & $script -Action Publish -Repository fixture/repo -Tag $selected.Tag
    if (-not $releaseTestState.published -or $releaseTestState.draft) { throw 'Release retry did not publish the recovered draft' }
    $selected = & $script -Action Select -Repository fixture/repo -DispatchCommit $dispatch
    if ($selected.Mode -ne 'complete' -or $selected.Tag -ne 'v1.2.3') {
        throw 'Rerunning an already completed dispatch would consume a new version'
    }
    Invoke-TestGit checkout --detach --quiet refs/remotes/origin/main
    New-Item -ItemType Directory -Path scripts | Out-Null
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'next-version.py') -Destination scripts
    $selected = & $script -Action Select -Repository fixture/repo -DispatchCommit (Invoke-TestGit rev-parse HEAD)
    if ($selected.Mode -ne 'new' -or $selected.Tag -ne 'v1.2.4' -or (Get-Content -LiteralPath VERSION.txt) -ne '1.2.4') {
        throw 'A new dispatch from main did not select the next release version'
    }
    Write-Output 'Release flow passed fresh selection, missing and interrupted release recovery, asset verification and completed rerun checks.'
} finally {
    Pop-Location
    $temp = (Resolve-Path -LiteralPath ([IO.Path]::GetTempPath())).Path.TrimEnd('\')
    $resolved = (Resolve-Path -LiteralPath $root).Path
    if ((Split-Path -Parent $resolved) -eq $temp) {
        Remove-Item -LiteralPath $resolved -Recurse -Force
    }
}
