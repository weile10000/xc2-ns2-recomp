# SPDX-License-Identifier: GPL-3.0-or-later
# Check a package tree, or an install made from it, against the layout the release promises.
#
#   pwsh tools\build\verify-package.ps1 -Path D:\dist\xc2-package-0.1.3
#   pwsh tools\build\verify-package.ps1 -Path D:\dist\xc2-test\XC2-package-dist-0.1.3 -ExpectedSpirv 12137
#
# Exit 0 when every check passes, 1 when one fails. make-package.ps1 runs it on the tree it just wrote;
# run it again on the folder a player ends up with, which is where debug leftovers accumulate.
param(
    [Parameter(Mandatory = $true)][string]$Path,
    [ValidateSet('auto', 'package', 'installed')][string]$Mode = 'auto',
    [int]$ExpectedSpirv = 0,
    [string]$ExpectCommit = '',
    [switch]$AllowNoFFmpeg    # make-package's own switch: a package built without the film decoders on purpose
)
$ErrorActionPreference = 'Stop'
$fails = New-Object System.Collections.ArrayList
function Fail([string]$what) { [void]$fails.Add($what); Write-Host ("  FAIL  " + $what) }
function Ok([string]$what) { Write-Host ("  ok    " + $what) }
function Need([string]$rel) {
    if (Test-Path -LiteralPath (Join-Path $Path $rel)) { Ok $rel } else { Fail ("missing: " + $rel) }
}
function Absent([string]$rel) {
    if (Test-Path -LiteralPath (Join-Path $Path $rel)) { Fail ("must not be here: " + $rel) } else { Ok ("absent: " + $rel) }
}

# ---- the release split, checked on the binary itself ---------------------------------------------------------------
# A release install runs the split: xc2_boot.exe is a stub that imports xc2_rt.dll, and the runtime lives in that DLL.
# A monolithic development build (toolsuilduild-boot.ps1) links the runtime straight into the exe and imports
# nothing of ours; it also takes its runtime from the bare runtime tree, whose media dependencies were found by
# different code than the release project's. On 2026-11-30 such a build reached a test install, its runtime had no
# libvorbis, and the second cutscene of a film pair froze for 34.8 s while every log looked healthy. The check below
# is what would have caught it in one line.
function Convert-RvaToOffset($bytes, $sections, [uint32]$rva) {
    foreach ($s in $sections) {
        if ($rva -ge $s.va -and $rva -lt ($s.va + [Math]::Max($s.rawSize, 1))) { return $s.raw + ($rva - $s.va) }
    }
    return -1
}
function Get-PeImportedDlls([string]$file) {
    $b = [System.IO.File]::ReadAllBytes($file)
    $pe = [BitConverter]::ToInt32($b, 0x3C)
    if ([BitConverter]::ToUInt32($b, $pe) -ne 0x00004550) { return @() }
    $coff = $pe + 4
    $nsec = [BitConverter]::ToUInt16($b, $coff + 2)
    $optSize = [BitConverter]::ToUInt16($b, $coff + 16)
    $opt = $coff + 20
    $magic = [BitConverter]::ToUInt16($b, $opt)
    $ddOff = if ($magic -eq 0x20B) { $opt + 112 } else { $opt + 96 }
    $impRva = [BitConverter]::ToUInt32($b, $ddOff + 8)
    if (-not $impRva) { return @() }
    $sections = @()
    $secOff = $opt + $optSize
    for ($i = 0; $i -lt $nsec; $i++) {
        $s = $secOff + $i * 40
        $sections += [pscustomobject]@{
            va      = [BitConverter]::ToUInt32($b, $s + 12)
            rawSize = [BitConverter]::ToUInt32($b, $s + 16)
            raw     = [BitConverter]::ToUInt32($b, $s + 20)
        }
    }
    $names = @()
    $d = Convert-RvaToOffset $b $sections $impRva
    while ($d -gt 0 -and ($d + 20) -le $b.Length) {
        $nameRva = [BitConverter]::ToUInt32($b, $d + 12)
        if (-not $nameRva) { break }
        $o = Convert-RvaToOffset $b $sections $nameRva
        if ($o -lt 0) { break }
        $end = $o
        while ($end -lt $b.Length -and $b[$end] -ne 0) { $end++ }
        $names += [System.Text.Encoding]::ASCII.GetString($b, $o, $end - $o)
        $d += 20
    }
    return $names
}
function Check-ReleaseSplit([string]$rel) {
    $exe = Join-Path $Path $rel
    $dlls = Get-PeImportedDlls $exe
    if ($dlls -contains 'xc2_rt.dll') { Ok ($rel + ' imports xc2_rt.dll (release split)') }
    else {
        $saw = if ($dlls.Count) { '; it imports: ' + ($dlls -join ', ') } else { '; it imports no DLLs at all' }
        Fail ($rel + ' does not import xc2_rt.dll, so this is a census or diagnostic build (build-boot.ps1), not a release binary' + $saw)
    }
}

if (-not (Test-Path -LiteralPath $Path)) { throw "no such tree: $Path" }
$Path = (Resolve-Path -LiteralPath $Path).Path
if ($Mode -eq 'auto') {
    # An install is one that was set up, or one the launcher has already migrated to app/ (the payload moves before
    # the first Set up, so the two markers are independent). Everything else is a package tree, which stays flat.
    $isInstall = (Test-Path -LiteralPath (Join-Path $Path 'setup_state.tsv')) -or
                 (Test-Path -LiteralPath (Join-Path $Path 'xc2_boot.exe')) -or
                 (Test-Path -LiteralPath (Join-Path $Path 'app\tools\python\python.exe'))
    $Mode = if ($isInstall) { 'installed' } else { 'package' }
}
Write-Host ("verify " + $Mode + ": " + $Path)

# ---- where the package payload lives -------------------------------------------------------------------------------
# A release zip is flat, because an older launcher refuses any other shape (update.rs checks runtime/xc2_rt.dll,
# engine/xc2_setup.py and tools/python/python.exe at the zip root). The launcher moves those five shipped trees into
# app/ on first start, so an installed tree is checked in app/ and a package tree is checked flat. A legacy install
# that has not been migrated yet is still legitimate and is checked flat too.
$Payload = ''
if ($Mode -eq 'installed' -and (Test-Path -LiteralPath (Join-Path $Path 'app\tools\python\python.exe'))) { $Payload = 'app' }
function P([string]$rel) { if ($Payload) { Join-Path $Payload $rel } else { $rel } }
if ($Payload) { Write-Host '  note  payload in app\ (installed layout)' }

# ---- what every tree carries ---------------------------------------------------------------------------------------
Need 'README.txt'
Need 'RELEASE-NOTES.md'
Need 'licenses'
Need 'xc2-launcher.exe'
Need (P (Join-Path 'runtime' 'xc2_rt.dll'))
# The film's hardware decoders. The runtime loads them from its own directory and the setup copies every runtime DLL
# beside the exe; a package that lost them still runs, but every 4K opening drops to the CPU decoders (§237, issue #2).
$ffDlls = @('avcodec-63.dll', 'avformat-63.dll', 'avutil-61.dll', 'swresample-7.dll', 'swscale-10.dll')
function MaybeNeed([string]$rel) {
    if ($AllowNoFFmpeg) { Write-Host ("  skip  " + $rel + " (no FFmpeg, on purpose)") } else { Need $rel }
}
if ($Mode -eq 'package') {
    foreach ($n in $ffDlls) { MaybeNeed (P (Join-Path 'runtime' $n)) }
    # The bundled overlay face: without it a machine with no Chinese or Korean system font draws '?' for every HUD
    # string taken from the game's message tables (overlay.cpp).
    Need (Join-Path 'fonts' 'SourceHanSansSC-Regular.otf')
    # The version of this payload (#92 phase 2). The launcher compares it with the marker inside app/, which is how a
    # package unpacked by hand over an existing install replaces app/ instead of being silently ignored.
    Need 'PAYLOAD-VERSION'
    $pv = (Get-Content -LiteralPath (Join-Path $Path 'PAYLOAD-VERSION') -Raw).Trim()
    if ($pv) { Ok ('payload version ' + $pv) } else { Fail 'PAYLOAD-VERSION is empty' }
    # The demangler the setup runs over the lift's dynsym. Optional on purpose: without it the sidecar keeps mangled
    # names, which is still readable enough to search, so a package without it is not broken.
    if (Test-Path -LiteralPath (Join-Path $Path (P 'tools\cxxfilt\llvm-cxxfilt.exe'))) { Ok 'tools\cxxfilt\llvm-cxxfilt.exe' }
    else { Write-Host '  note  no tools\cxxfilt\llvm-cxxfilt.exe: the setup will write mangled guest names' }
    $crtDir = Join-Path $Path (P 'tools\build\zig\crt')
    $crtObjs = @(Get-ChildItem -LiteralPath $crtDir -File -ErrorAction SilentlyContinue | Where-Object { $_.Extension -in '.o', '.obj' })
    $crtLibs = @(Get-ChildItem -LiteralPath $crtDir -File -ErrorAction SilentlyContinue | Where-Object { $_.Extension -in '.a', '.lib' })
    if (($crtObjs | Where-Object { $_.BaseName -ieq 'crt2' }) -and $crtLibs.Count -gt 0) {
        Ok ("tools\build\zig\crt ({0} files for Wine/Proton)" -f ($crtObjs.Count + $crtLibs.Count))
    } else {
        Fail 'missing or incomplete tools\build\zig\crt (need crt2 object and CRT/import archives for Wine/Proton)'
    }
} elseif (Test-Path -LiteralPath (Join-Path $Path (P 'runtime\avcodec-63.dll'))) {
    # An install made from a package that carries them must have them beside the exe: that is where Windows looks,
    # and an in-place upgrade used to leave them behind (0xC0000135, issue #2).
    foreach ($n in $ffDlls) { MaybeNeed $n }
}
Need (P (Join-Path 'engine' 'xc2_setup.py'))

# ---- the runtime's linker map -------------------------------------------------------------------------------------
# Nearly every frame of a freeze report is inside xc2_rt.dll, and the exe is Zig-linked with no map of its own: this is
# the only table that can name those frames. Checked, not merely present - a map from another build names the wrong
# function, and the runtime refuses one whose "Timestamp is" line is not the DLL's, so a package that shipped a stale map
# would quietly show offsets instead.
function Get-MapTimestamp([string]$file) {
    foreach ($l in (Get-Content -LiteralPath $file -TotalCount 8 -Encoding UTF8)) {
        $m = [regex]::Match($l, 'Timestamp is ([0-9A-Fa-f]{8})')
        if ($m.Success) { return [Convert]::ToUInt32($m.Groups[1].Value, 16) }
    }
    return $null
}
function Get-PeTimestamp([string]$file) {
    $b = [System.IO.File]::ReadAllBytes($file)
    $pe = [BitConverter]::ToInt32($b, 0x3C)
    return [BitConverter]::ToUInt32($b, $pe + 8)
}
function Check-RuntimeMap([string]$mapRel, [string]$dllRel) {
    if (-not (Test-Path -LiteralPath (Join-Path $Path $mapRel))) { Fail ('missing: ' + $mapRel); return }
    Ok $mapRel
    $mt = Get-MapTimestamp (Join-Path $Path $mapRel)
    $dt = Get-PeTimestamp (Join-Path $Path $dllRel)
    if ($null -eq $mt) { Fail ($mapRel + ' has no "Timestamp is" line, so it cannot belong to ' + $dllRel); return }
    if ($mt -eq $dt) { Ok ($mapRel + ' belongs to ' + $dllRel) }
    else { Fail ($mapRel + ' is from another build: map 0x' + $mt.ToString('x8') + ', dll 0x' + $dt.ToString('x8')) }
}
if ($Mode -eq 'package') {
    Check-RuntimeMap (P (Join-Path 'runtime' 'xc2_rt.map')) (P (Join-Path 'runtime' 'xc2_rt.dll'))
} else {
    # Beside the exe: that is where the runtime looks, and where the setup copies it.
    Check-RuntimeMap 'xc2_rt.map' 'xc2_rt.dll'
}

# ---- what must never be in either ----------------------------------------------------------------------------------
# Our own binaries never ship with a PDB. The one symbol file that does ship is the runtime's linker map, on purpose and
# checked above: it holds names, not debug info, and it is what names a crash report's DLL frames. The bundled tools may
# keep their PDBs: a .pdb under tools\ is the publisher's, not a debugging leftover of this project (tools\spirv_harness
# ships one per assembly).
# A played install writes nxrt.log by itself; that is the runtime's log, not a leftover. It still must not be in a
# package that has never been run.
$logAllowed = ($Mode -eq 'installed')
$forbidden = Get-ChildItem -LiteralPath $Path -Recurse -File -Force -ErrorAction SilentlyContinue | Where-Object {
    $rel = $_.FullName.Substring($Path.Length + 1)
    ($_.Name -like '*.pdb' -and $rel -notlike 'tools\*' -and $rel -notlike 'app\tools\*') -or ($_.Name -like 'nxrt.log*' -and -not $logAllowed) -or
    $_.Name -like 'stall_*.txt' -or $_.Name -like '*.bak-*' -or $_.Name -like '*.ilk' -or $_.Name -like '*.dmp' -or $_.Name -eq 'core'
}
if ($forbidden) {
    foreach ($f in $forbidden) { Fail ("debug leftover: " + $f.FullName.Substring($Path.Length + 1) + " (" + [math]::Round($f.Length / 1MB, 1) + " MB)") }
} else { Ok 'no pdb, log, stall or backup files' }

if ($Mode -eq 'package') {
    foreach ($d in 'setup_state.tsv', 'xc2_boot.exe', 'shader_cache', 'nup_dump', 'exefs', 'romfs', 'save', 'work', 'setup.log', 'nxrt.ini', 'app') {
        Absent $d
    }
    Ok 'package mode: no install artefacts'
} else {
    Need 'xc2_boot.exe'
    if (Test-Path -LiteralPath (Join-Path $Path 'xc2_boot.exe')) { Check-ReleaseSplit 'xc2_boot.exe' }
    # Written by the setup from the player's own lift (the names are the game's, so they are never shipped). Without it a
    # dump shows f_<VA> for every lifted frame; an install that predates it is old, not broken, hence a note.
    if (Test-Path -LiteralPath (Join-Path $Path 'xc2_boot.names')) { Ok 'xc2_boot.names' }
    else { Write-Host '  note  no xc2_boot.names: a dump will show f_<VA> for every lifted frame' }
    Need 'setup_state.tsv'
    Need 'nxrt.ini'
    # The payload lives in exactly one place. Half a migration is worse than none: the launcher would load tools from
    # app/ while an older copy of runtime/ still sits at the root, and the next update would leave both behind.
    if ($Payload) {
        foreach ($d in 'runtime', 'tools', 'engine', 'xc2', 'third_party') {
            if (Test-Path -LiteralPath (Join-Path $Path $d)) { Fail ("the payload is in two places: " + $d + "\ is still at the root beside app\") }
        }
    } else {
        Write-Host '  note  flat install (no app\ yet: the launcher moves the payload on the next start)'
    }
    $state = Get-Content -LiteralPath (Join-Path $Path 'setup_state.tsv') -Raw
    if ($state -match 'finished\s+1') { Ok 'setup finished' } else { Fail "setup_state.tsv does not say finished: $($state.Trim())" }
    # build.json is the only thing that ties an exe to a commit: check it when the caller names one.
$manifest = Join-Path $Path 'build.json'
if (-not (Test-Path -LiteralPath $manifest)) { $manifest = Join-Path $Path 'build.json' }
if ($ExpectCommit) {
    if (-not (Test-Path -LiteralPath $manifest)) { Fail "no build.json in $Path, so the commit cannot be checked" }
    else {
        $j = Get-Content -LiteralPath $manifest -Raw | ConvertFrom-Json
        $want = $ExpectCommit.ToLower(); $got = ([string]$j.commit).ToLower()
        if ($got.StartsWith($want)) { Ok ("build.json: " + $got.Substring(0, [Math]::Min(7, $got.Length)) + " " + $j.profile) }
        else { Fail ("build.json says " + $got + ", expected " + $want) }
    }
} elseif (Test-Path -LiteralPath $manifest) {
    $j = Get-Content -LiteralPath $manifest -Raw | ConvertFrom-Json
    Write-Host ("  note  build.json: " + ([string]$j.commit).Substring(0, 7) + " " + $j.profile)
}
$spvDir = Join-Path $Path 'shader_cache\spirv'
    if (Test-Path -LiteralPath $spvDir) {
        $n = (Get-ChildItem -LiteralPath $spvDir -Filter '*.spv' -File -ErrorAction SilentlyContinue).Count
        if ($ExpectedSpirv -gt 0) {
            if ($n -eq $ExpectedSpirv) { Ok ("shader cache: $n modules") } else { Fail ("shader cache: $n modules, expected $ExpectedSpirv") }
        } else { Ok ("shader cache: $n modules") }
    } else { Fail 'missing: shader_cache\spirv' }
    foreach ($d in 'work', 'save', 'nup_dump') {
        if (Test-Path -LiteralPath (Join-Path $Path $d)) { Write-Host ("  note  " + $d + " is present (install data, not shipped)") }
    }
}

Write-Host ''
if ($fails.Count) {
    Write-Host ("FAILED: " + $fails.Count + " check(s)")
    exit 1
}
Write-Host 'verify: all checks pass'
exit 0
