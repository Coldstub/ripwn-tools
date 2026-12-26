<#
    ripwn one-liner installer for Windows x64
    ------------------------------------------
    Downloads the release zip from GitHub, verifies its SHA-256 against the
    published SHA256SUMS file, extracts to %LOCALAPPDATA%\ripwn, and adds
    %LOCALAPPDATA%\ripwn\bin to the user PATH.

    Install the latest release:

        iwr -useb https://raw.githubusercontent.com/Coldstub/ripwn-tools/main/install.ps1 | iex

    Pin a specific version or override defaults:

        & ([scriptblock]::Create((iwr -useb https://raw.githubusercontent.com/Coldstub/ripwn-tools/main/install.ps1).Content)) -Version v1.0.0 -Force

    From a POSIX shell:

        powershell -NoProfile -ExecutionPolicy Bypass -Command "iwr -useb https://raw.githubusercontent.com/Coldstub/ripwn-tools/main/install.ps1 | iex"

    No admin rights required; this is a per-user install.
#>
[CmdletBinding()]
param(
    [string]$Version    = 'latest',
    [string]$InstallDir = (Join-Path $env:LOCALAPPDATA 'ripwn'),
    [string]$Repo       = 'Coldstub/ripwn-tools',
    [string]$Source     = '',        # optional file:// URL or local path to a pre-downloaded zip (for CI / offline / dry-run)
    [switch]$NoPath,
    [switch]$Force
)

$ErrorActionPreference = 'Stop'
$ProgressPreference    = 'SilentlyContinue'

function Say([string]$t, [ConsoleColor]$c = 'Cyan') { Write-Host "[ripwn] $t" -ForegroundColor $c }

function Get-Sha256([string]$Path) {
    $sha = [System.Security.Cryptography.SHA256]::Create()
    $fs  = [IO.File]::OpenRead($Path)
    try   { return ([System.BitConverter]::ToString($sha.ComputeHash($fs)) -replace '-', '').ToLower() }
    finally { $fs.Dispose(); $sha.Dispose() }
}

# ---------- Preflight
if (-not [Environment]::Is64BitOperatingSystem) {
    throw 'ripwn requires 64-bit Windows'
}
$psMajor = $PSVersionTable.PSVersion.Major
if ($psMajor -lt 5) {
    throw "ripwn installer requires PowerShell 5+ (detected v$psMajor)"
}

# ---------- Resolve version + download URLs
if (-not $Source) {
    if ($Version -eq 'latest') {
        Say "resolving latest release from github.com/$Repo"
        $headers = @{ 'User-Agent' = 'ripwn-installer' }
        try {
            $rel     = Invoke-RestMethod -Uri "https://api.github.com/repos/$Repo/releases/latest" -Headers $headers
            $Version = $rel.tag_name
        }
        catch {
            throw "could not query GitHub API: $($_.Exception.Message)"
        }
    }
    if ($Version -notmatch '^v\d+\.\d+\.\d+') {
        throw "version must look like 'vMAJOR.MINOR.PATCH' (got '$Version')"
    }
    Say "version: $Version"
}

$asset   = "ripwn-$Version-win-x64.zip"
$zipUrl  = "https://github.com/$Repo/releases/download/$Version/$asset"
$sumsUrl = "https://github.com/$Repo/releases/download/$Version/SHA256SUMS"

# ---------- Download + verify
$tmp = Join-Path $env:TEMP "ripwn-install-$(Get-Date -Format yyyyMMddHHmmss)-$([Guid]::NewGuid().ToString('N').Substring(0,8))"
New-Item -ItemType Directory -Path $tmp -Force | Out-Null

try {
    $zipPath = Join-Path $tmp $asset

    if ($Source) {
        Say "using local source: $Source"
        if ($Source -like 'file://*') {
            $local = [Uri]::new($Source).LocalPath
        }
        else {
            $local = $Source
        }
        Copy-Item -LiteralPath $local -Destination $zipPath -Force
    }
    else {
        Say "downloading $zipUrl"
        Invoke-WebRequest -Uri $zipUrl -OutFile $zipPath -UseBasicParsing
    }

    # Verify SHA-256 — hard fail if SHA256SUMS exists and the entry is missing or mismatched
    $expected = $null
    if (-not $Source) {
        try {
            $resp = Invoke-WebRequest -Uri $sumsUrl -UseBasicParsing
            $sums = $resp.Content
            if ($sums -is [byte[]]) {
                # PS 5.1 Invoke-WebRequest returns byte[] when no charset is advertised;
                # SHA256SUMS is always ASCII.
                $sums = [System.Text.Encoding]::UTF8.GetString($sums)
            }
            foreach ($rawLine in ($sums -split "`r?`n")) {
                $line = $rawLine.Trim()
                if ($line.Length -lt 66) { continue }
                $hashField = $line.Substring(0, 64)
                if ($hashField -notmatch '^[0-9a-fA-F]{64}$') { continue }
                $pathField = $line.Substring(64).TrimStart()
                # sha256sum uses a leading '*' in binary mode to mark the filename.
                if ($pathField.StartsWith('*')) { $pathField = $pathField.Substring(1) }
                if ($pathField -eq $asset) {
                    $expected = $hashField.ToLower()
                    break
                }
            }
            if (-not $expected) {
                throw "SHA256SUMS present but no line matches '$asset'"
            }
        }
        catch [System.Net.WebException] {
            Say 'no SHA256SUMS published for this release; skipping hash verification' Yellow
        }
    }

    if ($expected) {
        $actual = Get-Sha256 -Path $zipPath
        if ($actual -ne $expected) {
            throw "SHA-256 mismatch for ${asset}: expected $expected, got $actual"
        }
        Say "sha256 verified: $actual" Green
    }

    # ---------- Install
    if (Test-Path -LiteralPath $InstallDir) {
        $existingExe = Join-Path $InstallDir 'bin\ripwn.exe'
        if ((Test-Path -LiteralPath $existingExe) -and -not $Force) {
            $cur = ''
            try { $cur = (& $existingExe --version 2>$null) -join ' ' } catch { }
            Say "existing install detected at $InstallDir ($cur)" Yellow
            throw "re-run with -Force to overwrite, or pass -InstallDir <path>"
        }
        Remove-Item -Recurse -Force -LiteralPath $InstallDir
    }
    New-Item -ItemType Directory -Path $InstallDir -Force | Out-Null

    Say "extracting to $InstallDir"
    Expand-Archive -Path $zipPath -DestinationPath $InstallDir -Force
}
finally {
    Remove-Item -Recurse -Force -LiteralPath $tmp -ErrorAction SilentlyContinue
}

$binDir = Join-Path $InstallDir 'bin'
$exe    = Join-Path $binDir 'ripwn.exe'
if (-not (Test-Path -LiteralPath $exe)) {
    throw "install artifact is missing bin\ripwn.exe (unexpected zip layout)"
}

# ---------- PATH
if (-not $NoPath) {
    $userPath = [Environment]::GetEnvironmentVariable('Path', 'User')
    $parts    = if ($userPath) { $userPath -split ';' | Where-Object { $_ } } else { @() }
    if ($parts -notcontains $binDir) {
        $newParts = @($binDir) + $parts
        $newPath  = ($newParts -join ';')
        [Environment]::SetEnvironmentVariable('Path', $newPath, 'User')

        # Broadcast WM_SETTINGCHANGE so Explorer/other shells reload Env
        $sig = @'
[DllImport("user32.dll", SetLastError=true, CharSet=CharSet.Auto)]
public static extern IntPtr SendMessageTimeout(IntPtr hWnd, uint Msg, UIntPtr wParam, string lParam, uint fuFlags, uint uTimeout, out UIntPtr lpdwResult);
'@
        if (-not ('Win32.RipwnEnv' -as [type])) {
            Add-Type -Namespace Win32 -Name RipwnEnv -MemberDefinition $sig | Out-Null
        }
        [UIntPtr]$outResult = [UIntPtr]::Zero
        [void][Win32.RipwnEnv]::SendMessageTimeout(
            [IntPtr]0xffff, 0x1A, [UIntPtr]::Zero, 'Environment', 2, 5000, [ref]$outResult)

        Say "added $binDir to user PATH" Green
        Say "to use ripwn in THIS shell without reopening it, run:" Yellow
        Write-Host "    `$env:Path = '$binDir;' + `$env:Path" -ForegroundColor Yellow
    }
    else {
        Say "$binDir already in user PATH"
    }
}

# ---------- Verify
$ver = (& $exe --version 2>&1) -join ' '
Say "installed: $ver" Green
Say "try:  ripwn --tg --list-builds"
Say "docs: https://github.com/$Repo#readme"
