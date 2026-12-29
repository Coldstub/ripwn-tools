<#
    scripts/make_release.ps1
    -------------------------
    Build a release artifact for ripwn on this workstation.

    Produces, next to the repo root:
        ripwn-<Version>-win-x64.zip
        ripwn-<Version>-win-x64.zip.sha256
        SHA256SUMS               (aggregated; one line per asset in the release)

    The zip extracts to %LOCALAPPDATA%\ripwn with the install layout:

        bin\ripwn.exe
        registry\telegram\*.json
        LICENSE
        README.md                (short install/usage; the full README stays in the repo)
        VERSION

    Usage:
        pwsh -NoProfile -ExecutionPolicy Bypass -File scripts/make_release.ps1 -Version v1.0.0

    Requires that scripts/build.cmd has already produced bin/ripwn.exe (or pass -Rebuild).
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Version,
    [string]$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path,
    [string]$OutDir   = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path,
    [switch]$Rebuild
)

$ErrorActionPreference = 'Stop'

function Say([string]$t, [ConsoleColor]$c = 'Cyan') { Write-Host "[release] $t" -ForegroundColor $c }

function Get-Sha256([string]$Path) {
    $sha = [System.Security.Cryptography.SHA256]::Create()
    $fs  = [IO.File]::OpenRead($Path)
    try   { return ([System.BitConverter]::ToString($sha.ComputeHash($fs)) -replace '-', '').ToLower() }
    finally { $fs.Dispose(); $sha.Dispose() }
}

if ($Version -notmatch '^v\d+\.\d+\.\d+') {
    throw "Version must look like vMAJOR.MINOR.PATCH (got '$Version')"
}

$repo = (Resolve-Path -LiteralPath $RepoRoot).Path
$out  = (Resolve-Path -LiteralPath $OutDir).Path

# ---------- Build (optional)
if ($Rebuild -or -not (Test-Path (Join-Path $repo 'bin\ripwn.exe'))) {
    Say 'building ripwn.exe'
    if (-not $env:VCVARS64) {
        throw 'VCVARS64 is not set; cannot invoke scripts\build.cmd'
    }
    & cmd /c "call `"$env:VCVARS64`" >nul && cd /d `"$repo`" && call scripts\build.cmd"
    if ($LASTEXITCODE -ne 0) { throw "build.cmd exited $LASTEXITCODE" }
}

if ($Rebuild -or -not (Test-Path (Join-Path $repo 'bin\ripwn-quill.exe'))) {
    Say 'building ripwn-quill.exe'
    if (-not $env:VCVARS64) {
        throw 'VCVARS64 is not set; cannot invoke apps\ripwn-quill\build.cmd'
    }
    & cmd /c "call `"$env:VCVARS64`" >nul && cd /d `"$repo`" && call apps\ripwn-quill\build.cmd"
    if ($LASTEXITCODE -ne 0) { throw "apps\ripwn-quill\build.cmd exited $LASTEXITCODE" }
}

$exe      = Join-Path $repo 'bin\ripwn.exe'
$exeQuill = Join-Path $repo 'bin\ripwn-quill.exe'
if (-not (Test-Path $exe))      { throw "missing $exe" }
if (-not (Test-Path $exeQuill)) { throw "missing $exeQuill" }

$reportedVersion      = (& $exe --version 2>&1) -join ' '
$reportedVersionQuill = (& $exeQuill --version 2>&1) -join ' '
Say "ripwn.exe reports:        $reportedVersion"
Say "ripwn-quill.exe reports:  $reportedVersionQuill"
$want = $Version.TrimStart('v')
if ($reportedVersion -notmatch [regex]::Escape($want)) {
    Say "WARNING: ripwn.exe does not advertise $want ($reportedVersion)" Yellow
}
# ripwn-quill has its own version cadence; do not gate on it.

# ---------- Stage
$stage = Join-Path $env:TEMP "ripwn-stage-$want-$([Guid]::NewGuid().ToString('N').Substring(0,8))"
New-Item -ItemType Directory -Path $stage -Force | Out-Null
try {
    New-Item -ItemType Directory -Path (Join-Path $stage 'bin')               -Force | Out-Null
    New-Item -ItemType Directory -Path (Join-Path $stage 'registry\telegram') -Force | Out-Null

    Copy-Item -LiteralPath $exe                            -Destination (Join-Path $stage 'bin\ripwn.exe')       -Force
    Copy-Item -LiteralPath $exeQuill                       -Destination (Join-Path $stage 'bin\ripwn-quill.exe') -Force
    Copy-Item -LiteralPath (Join-Path $repo 'LICENSE')     -Destination $stage                                   -Force
    Get-ChildItem -LiteralPath (Join-Path $repo 'registry\telegram') -Filter '*.json' -File |
        Copy-Item -Destination (Join-Path $stage 'registry\telegram') -Force

    # Short README
    @"
ripwn $Version (Windows x64)

Installed layout (relative to this directory):

    bin\ripwn.exe
    bin\ripwn-quill.exe
    registry\telegram\<sha256>.json
    LICENSE

Add bin\ to PATH (the installer does this automatically), then:

    ripwn --help
    ripwn --tg --list-builds
    ripwn --tg --check --all --pid <telegram-pid>

    ripwn-quill --help
    ripwn-quill --tcp 127.0.0.1:9444 status

Sibling binaries: ripwn.exe (the --tg toolkit) and ripwn-quill.exe (the
loveletter operator console) share the install directory and the brand,
nothing else. See docs/architecture.md for why.

Full documentation: https://github.com/Coldstub/ripwn-tools

License: MIT (see LICENSE).
"@ | Out-File -LiteralPath (Join-Path $stage 'README.md') -Encoding ascii

    # VERSION
    "$Version`n" | Out-File -LiteralPath (Join-Path $stage 'VERSION') -Encoding ascii -NoNewline

    # ---------- Package
    $asset = "ripwn-$Version-win-x64.zip"
    $zip   = Join-Path $out $asset
    if (Test-Path -LiteralPath $zip) { Remove-Item -Force -LiteralPath $zip }

    Say "packaging $zip"
    Push-Location $stage
    try {
        # Compress-Archive is order-stable but writes UTC timestamps; deterministic enough for a release.
        Compress-Archive -Path (Get-ChildItem -Force -Name) -DestinationPath $zip -CompressionLevel Optimal
    }
    finally { Pop-Location }

    # ---------- Hashes
    $zipHash  = Get-Sha256 -Path $zip
    $shaFile  = "$zip.sha256"
    "$zipHash *$asset`n" | Out-File -LiteralPath $shaFile -Encoding ascii -NoNewline

    $sumsPath = Join-Path $out 'SHA256SUMS'
    "$zipHash *$asset`n" | Out-File -LiteralPath $sumsPath -Encoding ascii -NoNewline

    Say "sha256: $zipHash" Green
    Say "wrote $zip"
    Say "wrote $shaFile"
    Say "wrote $sumsPath"
}
finally {
    Remove-Item -Recurse -Force -LiteralPath $stage -ErrorAction SilentlyContinue
}
