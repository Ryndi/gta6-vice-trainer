param(
    [Parameter(Mandatory)][ValidateSet('Select','Publish')][string]$Action,
    [Parameter(Mandatory)][ValidatePattern('^[\w.-]+/[\w.-]+$')][string]$Repository,
    [string]$DispatchCommit,
    [string]$Tag,
    [string]$Notes
)
$ErrorActionPreference = 'Stop'

function Invoke-ReleaseGit {
    git @args
    if ($LASTEXITCODE) { throw "Git release command failed: $args" }
}

function Invoke-ReleaseGh {
    gh @args
    if ($LASTEXITCODE) { throw "GitHub $($args[0]) $($args[1]) failed ($LASTEXITCODE)" }
}

function Get-ReleaseState([string]$ReleaseTag) {
    $filter = ".[] | select(.tag_name == `"$ReleaseTag`") | .draft"
    $result = @(Invoke-ReleaseGh api "repos/$Repository/releases" --paginate --jq $filter)
    if ($result.Count -eq 0) { return 'missing' }
    if ($result.Count -eq 1) {
        if ($result[0] -ceq 'true') { return 'draft' }
        if ($result[0] -ceq 'false') { return 'published' }
    }
    throw "Ambiguous release state for $ReleaseTag"
}

if ($Action -eq 'Select') {
    $main = Invoke-ReleaseGit rev-parse refs/remotes/origin/main
    $version = (Invoke-ReleaseGit show "${main}:VERSION.txt").Trim()
    $currentTag = "v$version"
    if ($currentTag -notmatch '^v(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)$') { throw 'Invalid VERSION.txt on main' }
    $releaseCommit = git rev-parse --verify --quiet "refs/tags/$currentTag^{commit}"
    if ($LASTEXITCODE -eq 0) {
        Invoke-ReleaseGit merge-base --is-ancestor $releaseCommit $main
        $tagVersion = (Invoke-ReleaseGit show "${releaseCommit}:VERSION.txt").Trim()
        if ($tagVersion -cne $version) { throw "Version file disagrees with $currentTag" }
        if ((Get-ReleaseState $currentTag) -ne 'published') {
            Invoke-ReleaseGit checkout --detach --quiet $releaseCommit
            return @{ Tag=$currentTag; Mode='resume' }
        }
        # A retry of the dispatch that already created this release should be a no-op.
        $parents = (Invoke-ReleaseGit rev-list --parents -n 1 $releaseCommit).Split(' ')
        if ($parents.Count -gt 1 -and $parents[1] -eq $DispatchCommit) {
            return @{ Tag=$currentTag; Mode='complete' }
        }
    } elseif ($LASTEXITCODE -ne 1) {
        throw "Could not check for the $currentTag tag"
    }
    if ($main -ne $DispatchCommit -or (Invoke-ReleaseGit rev-parse HEAD) -ne $main) {
        throw 'Main moved since this dispatch. Start a new release from main.'
    }
    $next = python ./scripts/next-version.py
    if ($LASTEXITCODE -or $next -notmatch '^(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)$') {
        throw 'Could not select a release version'
    }
    Set-Content -LiteralPath VERSION.txt -Value $next -Encoding ascii
    return @{ Tag="v$next"; Mode='new' }
}

if ($Tag -notmatch '^v(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)$') { throw 'Invalid release tag' }
$tagCommit = Invoke-ReleaseGit rev-parse --verify "refs/tags/$Tag^{commit}"
if ($tagCommit -ne (Invoke-ReleaseGit rev-parse HEAD)) { throw "The release did not build from $Tag" }
$state = Get-ReleaseState $Tag
if ($state -eq 'published') { return }

$assets = @("dist/GTA6ViceTrainer-$Tag-win-x64.zip",'dist/manifest.json','dist/manifest.sig')
if ($state -eq 'draft') {
    Invoke-ReleaseGh release upload $Tag @assets --clobber --repo $Repository
} else {
    $noteArguments = @('--generate-notes')
    if ($Notes) {
        Set-Content -LiteralPath 'dist/publish-notes.txt' -Value $Notes -Encoding utf8
        $noteArguments = @('--notes-file','dist/publish-notes.txt')
    }
    Invoke-ReleaseGh release create $Tag @assets --draft --verify-tag --title "GTA 6 Vice Trainer $Tag" --repo $Repository @noteArguments
}

$verificationDir = Join-Path ([IO.Path]::GetTempPath()) ("trainer-release-verify-" + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $verificationDir | Out-Null
try {
    $patterns = @()
    foreach ($asset in $assets) { $patterns += @('--pattern',(Split-Path -Leaf $asset)) }
    Invoke-ReleaseGh release download $Tag --dir $verificationDir --repo $Repository @patterns
    foreach ($asset in $assets) {
        $downloaded = Join-Path $verificationDir (Split-Path -Leaf $asset)
        if ((Get-FileHash -LiteralPath $downloaded).Hash -cne (Get-FileHash -LiteralPath $asset).Hash) {
            throw "Uploaded release asset differs from the verified package: $asset"
        }
    }
    Invoke-ReleaseGh release edit $Tag --draft=false --latest --repo $Repository
} finally {
    [IO.Directory]::Delete($verificationDir,$true)
}
