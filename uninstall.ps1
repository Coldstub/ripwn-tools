<#
    ripwn uninstaller for Windows
    -----------------------------
    Removes %LOCALAPPDATA%\ripwn (or -InstallDir) and strips its bin directory
    from the user PATH. Does not touch the system PATH.

        iwr -useb https://raw.githubusercontent.com/Coldstub/ripwn-tools/main/uninstall.ps1 | iex
#>
[CmdletBinding()]
param(
    [string]$InstallDir = (Join-Path $env:LOCALAPPDATA 'ripwn'),
    [switch]$KeepFiles
)

$ErrorActionPreference = 'Stop'

function Say([string]$t, [ConsoleColor]$c = 'Cyan') { Write-Host "[ripwn] $t" -ForegroundColor $c }

$binDir = Join-Path $InstallDir 'bin'

# Strip from user PATH
$userPath = [Environment]::GetEnvironmentVariable('Path', 'User')
if ($userPath) {
    $parts   = $userPath -split ';' | Where-Object { $_ }
    $keep    = $parts | Where-Object { $_ -ne $binDir }
    if (@($keep).Count -ne @($parts).Count) {
        [Environment]::SetEnvironmentVariable('Path', ($keep -join ';'), 'User')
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
        Say "removed $binDir from user PATH" Green
    }
    else {
        Say "$binDir was not in user PATH"
    }
}

# Remove install dir
if (-not $KeepFiles) {
    if (Test-Path -LiteralPath $InstallDir) {
        Remove-Item -Recurse -Force -LiteralPath $InstallDir
        Say "removed $InstallDir" Green
    }
    else {
        Say "$InstallDir did not exist"
    }
}
else {
    Say "-KeepFiles: left $InstallDir in place" Yellow
}

Say 'uninstall complete' Green
