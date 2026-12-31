# updater.ps1 - downloads the latest Ardvark release and installs it
#
# Files come from the latest GitHub release of gooneralert/Ardvark-Windows:
#   Ardvark.exe  - the app. It is one file (the backend is inside it) and is
#                  copied next to this script.
# Downloads use curl.exe.
#
# After the file is installed, a shortcut (Ardvark.lnk) is created next
# to this script and points to Ardvark.exe.

[CmdletBinding()]
param()

$Repo         = 'gooneralert/Ardvark-Windows'
$ApiUrl       = "https://api.github.com/repos/$Repo/releases/latest"
$FallbackBase = "https://github.com/$Repo/releases/latest/download"
$ExeName      = 'Ardvark.exe'

try {
    $ErrorActionPreference = 'Stop'
    $scriptDir = $PSScriptRoot
    if (-not $scriptDir) { $scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path }

    $tempDir = Join-Path $env:TEMP 'ardvark_update'
    if (Test-Path -LiteralPath $tempDir) { Remove-Item -LiteralPath $tempDir -Recurse -Force }
    New-Item -ItemType Directory -Path $tempDir -Force | Out-Null

    # ---- Step 1: find the latest release ----
    Write-Host '[*] Checking the latest Ardvark release...'
    $exeUrl = $null
    $tag = ''
    try {
        $apiText = & curl.exe -sL --fail -A 'Ardvark-Updater' -H 'Accept: application/vnd.github+json' --max-time 30 $ApiUrl
        if ($LASTEXITCODE -eq 0 -and $apiText) {
            $release = $apiText | ConvertFrom-Json
            $tag = [string]$release.tag_name
            foreach ($asset in @($release.assets)) {
                if ($asset.name -ieq $ExeName) { $exeUrl = [string]$asset.browser_download_url }
            }
            if (-not $exeUrl) {
                $other = @($release.assets | Where-Object { $_.name -match '\.exe$' }) | Select-Object -First 1
                if ($other) { $exeUrl = [string]$other.browser_download_url }
            }
        }
    } catch { }
    if (-not $exeUrl) { $exeUrl = "$FallbackBase/$ExeName" }
    if ($tag) {
        Write-Host "[*] Latest release is $tag."
    } else {
        Write-Host '[*] Using the latest release download link.'
    }

    # ---- Step 2: download the exe ----
    Write-Host '[*] Downloading Ardvark.exe (using curl.exe)...'
    $newExe = Join-Path $tempDir $ExeName
    & curl.exe -L --fail --silent --show-error -A 'Ardvark-Updater' -o $newExe $exeUrl
    if ($LASTEXITCODE -ne 0) {
        throw "Failed to download Ardvark.exe (curl exit code $LASTEXITCODE). Check your internet connection and that a release exists at https://github.com/$Repo/releases/latest"
    }
    if (-not (Test-Path -LiteralPath $newExe -PathType Leaf)) {
        throw 'Download failed: Ardvark.exe was not saved.'
    }

    # A real Windows program starts with "MZ".
    $stream = [System.IO.File]::OpenRead($newExe)
    try {
        $magic = New-Object byte[] 2
        $read = $stream.Read($magic, 0, 2)
    } finally {
        $stream.Close()
    }
    if ($read -lt 2 -or $magic[0] -ne 0x4D -or $magic[1] -ne 0x5A) {
        throw 'The downloaded file is not a Windows program. The release file may be wrong.'
    }

    # ---- Step 3: install the new exe ----
    $targetExe = Join-Path $scriptDir $ExeName
    Write-Host '[*] Installing Ardvark.exe...'
    try {
        Copy-Item -LiteralPath $newExe -Destination $targetExe -Force
    } catch {
        throw 'Could not replace Ardvark.exe. Close Ardvark and run the updater again.'
    }

    # ---- Step 4: create or refresh the shortcut ----
    Write-Host '[*] Creating shortcut...'
    $shortcutPath = Join-Path $scriptDir 'Ardvark.lnk'
    $wsShell = New-Object -ComObject WScript.Shell
    $shortcut = $wsShell.CreateShortcut($shortcutPath)
    $shortcut.TargetPath = $targetExe
    $shortcut.WorkingDirectory = $scriptDir
    $shortcut.Save()

    Remove-Item -LiteralPath $tempDir -Recurse -Force -ErrorAction SilentlyContinue

    Write-Host ''
    Write-Host '[+] Ardvark is up to date.'
    if ($tag) { Write-Host "    Release  : $tag" }
    Write-Host "    App      : $targetExe"
    Write-Host "    Shortcut : $shortcutPath"
    Write-Host ''
    exit 0
} catch {
    Write-Host ''
    Write-Host "[!] Error: $($_.Exception.Message)"
    if ($tempDir) { Remove-Item -LiteralPath $tempDir -Recurse -Force -ErrorAction SilentlyContinue }
    exit 1
}
