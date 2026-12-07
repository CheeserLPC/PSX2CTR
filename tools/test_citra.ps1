param(
    [string]$Target = "",
    [string]$Config = "",
    [string]$BuildDir = "build-3ds",
    [string]$MakeDir = ".",
    [string]$CitraExe = "",
    [int]$Seconds = 5,
    [switch]$NoBuild,
    [string]$LogFilter = "\[CD\]|\[BIOS\]|\[OVL\]|\[HEAP\]",
    [string]$SdmcLog = "",
    [string]$Addr2Line = "C:\devkitPro\devkitARM\bin\arm-none-eabi-addr2line.exe"
)

$ErrorActionPreference = "Stop"
if (Test-Path "C:\devkitPro\msys2\usr\bin") {
    $env:PATH = "C:\devkitPro\msys2\usr\bin;$env:PATH"
}

if ([string]::IsNullOrWhiteSpace($Target)) {
    if (-not [string]::IsNullOrWhiteSpace($Config) -and (Test-Path $Config)) {
        $cfg = Get-Content $Config -Raw | ConvertFrom-Json
        if ($cfg.game_id) { $Target = [string]$cfg.game_id }
    }
    if ([string]::IsNullOrWhiteSpace($Target)) {
        $Target = "ps1_game"
    }
}

if (-not $NoBuild) {
    make -C $MakeDir -j8
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}

if ([string]::IsNullOrWhiteSpace($CitraExe)) {
    if ($env:CITRA_EXE -and (Test-Path $env:CITRA_EXE)) {
        $CitraExe = $env:CITRA_EXE
    } elseif (Test-Path "tools\citra\citra.exe") {
        $CitraExe = "tools\citra\citra.exe"
    } else {
        $cmd = Get-Command "citra.exe" -ErrorAction SilentlyContinue
        if ($cmd) { $CitraExe = $cmd.Source }
    }
}
if ([string]::IsNullOrWhiteSpace($CitraExe) -or -not (Test-Path $CitraExe)) {
    throw "Citra executable not found. Pass -CitraExe or set CITRA_EXE."
}

$rom3dsx = Join-Path $BuildDir "$Target.3dsx"
$elfPath = Join-Path $BuildDir "$Target.elf"
$stdoutLog = Join-Path $BuildDir "citra_stdout.log"
$stderrLog = Join-Path $BuildDir "citra_stderr.log"

$p = Start-Process -FilePath $CitraExe `
    -ArgumentList $rom3dsx `
    -PassThru `
    -RedirectStandardOutput $stdoutLog `
    -RedirectStandardError $stderrLog

Start-Sleep -Seconds $Seconds
if (!$p.HasExited) {
    $p.Kill()
    $p.WaitForExit()
}

$lines = if (Test-Path $stderrLog) { Get-Content $stderrLog } else { @() }
$filteredLogs = if ($LogFilter) { $lines | Select-String $LogFilter } else { @() }
$memErrors = $lines | Select-String "HW\.Memory"
$panics = $lines | Select-String "Critical.*svc\.cpp:Break|Break reason: PANIC"

Write-Output "Filtered logs ($LogFilter): $($filteredLogs.Count)"
$filteredLogs | Select-Object -First 20

if (-not [string]::IsNullOrWhiteSpace($SdmcLog)) {
    $sdmcPath = Join-Path "$env:APPDATA\Citra\sdmc" $SdmcLog
    if (Test-Path $sdmcPath) {
        Write-Output "--- sdmc:/$SdmcLog ---"
        Get-Content $sdmcPath | Select-Object -Last 60
    }
}

Write-Output "HW.Memory errors: $($memErrors.Count)"
$memErrors | Select-Object -First 10

Write-Output "Critical/PANIC logs: $($panics.Count)"
$panics | Select-Object -First 10

$pcs = $memErrors | ForEach-Object {
    if ($_.Line -match "at PC (0x[0-9A-Fa-f]+)") { $Matches[1] }
} | Sort-Object -Unique

if ($pcs.Count -gt 0 -and (Test-Path $elfPath) -and (Test-Path $Addr2Line)) {
    Write-Output "--- addr2line ---"
    & $Addr2Line -e $elfPath -f -C -p @pcs
}
