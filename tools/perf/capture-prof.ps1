# Capture a sampling profile of one game session with the runtime's own sampler ([prof] in nxrt.ini), then restore
# the config. No profiler to install, no admin rights, no ETW.
#
#   pwsh -File tools\perf\capture-prof.ps1                                   # 500 Hz, every thread
#   pwsh -File tools\perf\capture-prof.ps1 -Hz 1000 -Threads main,nvn-render
#   pwsh -File tools\perf\capture-prof.ps1 -ProfileFile config\profiles\dev.ini
#
# The folded stacks land in the profile's working directory (default: next to nxrt.ini); prof_report.py turns them
# into a table.
param(
    [int]$Hz = 500,
    [string]$Threads = "",
    [string]$Out = "",
    [string]$ProfileFile = "",
    [string]$Ini = ""
)
$ErrorActionPreference = "Stop"
$repo = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)   # tools\perf -> the checkout
if (-not $Ini) { $Ini = Join-Path $repo "xc2\build\boot\nxrt.ini" }
if (-not (Test-Path -LiteralPath $Ini)) { throw ("no nxrt.ini at " + $Ini + " - build the boot exe first") }
if (-not $Out) { $Out = Join-Path (Split-Path -Parent $Ini) "prof_samples.folded" }
Copy-Item -LiteralPath $Ini -Destination "$Ini.bak-prof" -Force
try {
    $lines = [System.IO.File]::ReadAllLines($Ini)
    $res = New-Object System.Collections.Generic.List[string]
    foreach ($l in $lines) {
        if ($l -match "^\s*\[(prof|test)\]") { continue }
        if ($l -match "^\s*(sample_hz|sample_out|sample_threads|record|replay|max_frames|replay_exit)\s*=") { continue }
        $res.Add($l)
    }
    $res.Add("")
    $res.Add("[prof]")
    $res.Add("sample_hz = $Hz")
    $res.Add("sample_out = $Out")
    if ($Threads) { $res.Add("sample_threads = $Threads") }
    [System.IO.File]::WriteAllLines($Ini, $res)
    Write-Host ("sampler: " + $Hz + " Hz -> " + $Out)
    if (Test-Path $Out) { Remove-Item -LiteralPath $Out -Force }
    $argv = @("-NoProfile", "-ExecutionPolicy", "Bypass", "-File", (Join-Path $repo "tools\run\play.ps1"))
    if ($ProfileFile) { $argv += @("-ProfileFile", (Join-Path $repo $ProfileFile)) }
    & pwsh @argv
    if (Test-Path $Out) {
        Write-Host ("captured: " + $Out + "  (" + [int]((Get-Item $Out).Length / 1KB) + " KB)")
        Write-Host ("report:   python tools\perf\prof_report.py '" + $Out + "'")
    } else { Write-Host "no sample file was written - the sampler flushes at shutdown, so close the game normally" }
} finally {
    Copy-Item -LiteralPath "$Ini.bak-prof" -Destination $Ini -Force
    Remove-Item -LiteralPath "$Ini.bak-prof" -Force
}