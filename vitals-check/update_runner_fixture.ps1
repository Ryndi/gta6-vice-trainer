param([string]$Mode,[switch]$WaitForExit,[int]$HostProcessId,[string]$LarpMods,
      [string]$InstalledVersion,[string]$StatusPath)

if (Test-Path -LiteralPath (Join-Path $LarpMods 'report-current')) {
    Set-Content -LiteralPath $StatusPath -Encoding ascii -Value "current|$InstalledVersion|$InstalledVersion"
    exit 0
}
exit 1
