# Copies the game assets to the Android device's app-specific external files dir (never into the APK, never
# into git; see ASSETS.md). Skips Blender sources, work-in-progress folders, *.prev-* backups and the *_tablet*
# low-LOD models (the Android build is the full-quality tier and never loads them).
#
#   powershell -File tools\push-assets-android.ps1 [-AssetsDir <path>] [-Serial <adb serial>]
param(
    [string]$AssetsDir,
    [string]$Serial
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$sdk = if ($env:ANDROID_HOME) { $env:ANDROID_HOME } else { Join-Path $env:LOCALAPPDATA 'Android\Sdk' }
$adb = Join-Path $sdk 'platform-tools\adb.exe'
$package = 'com.ryanccrawford.u11starfighter'
$dest = "/sdcard/Android/data/$package/files"

if (-not $AssetsDir) {
    # A git worktree only has the small tracked assets; fall back to the main checkout beside it.
    foreach ($c in @((Join-Path $root 'assets'), (Join-Path (Split-Path $root -Parent) 'shooter\assets'))) {
        if (Test-Path (Join-Path $c 'models\player_starfighter.glb')) { $AssetsDir = $c; break }
    }
}
if (-not $AssetsDir -or -not (Test-Path (Join-Path $AssetsDir 'models\player_starfighter.glb'))) {
    throw 'No full assets folder found. Run tools\assets-sync.ps1 pull, or pass -AssetsDir.'
}

# Ignore offline / unauthorized entries; with one usable device no -Serial is needed.
$online = @(& $adb devices | Select-Object -Skip 1 | Where-Object { $_ -match '\tdevice$' } | ForEach-Object { ($_ -split '\t')[0] })
if (-not $Serial) {
    if ($online.Count -eq 0) { throw 'No adb device. Connect the phone, enable USB debugging and accept the prompt.' }
    if ($online.Count -gt 1) { throw "More than one adb device ($($online -join ', ')); pass -Serial." }
    $Serial = $online[0]
}
$adbArgs = @('-s', $Serial)
Write-Host "Device: $Serial"

$stage = Join-Path $root 'out\android\assets-stage'
New-Item -ItemType Directory -Force $stage | Out-Null
robocopy $AssetsDir $stage /MIR /XF *.blend *.blend1 *.prev-* '*_tablet*' /XD develop /NFL /NDL /NJH /NJS /NP | Out-Null
if ($LASTEXITCODE -ge 8) { throw "robocopy failed ($LASTEXITCODE)" }
$mb = [math]::Round(((Get-ChildItem $stage -Recurse -File | Measure-Object Length -Sum).Sum) / 1MB)
Write-Host "Pushing $mb MB from $AssetsDir to $dest/assets"

$pkgName = 'com.ryanccrawford.u11starfighter'
$tmp = '/data/local/tmp/u11assets'
& $adb @adbArgs shell "rm -rf $tmp; mkdir -p $tmp; chmod 777 $tmp" | Out-Null
& $adb @adbArgs push "$stage\." "$tmp/" 2>&1 | Select-Object -Last 1
# Shell-owned files under Android/data can be unreadable by the app (EACCES on recent Pixels),
# so copy into the app's private files dir with run-as (needs the debuggable build).
& $adb @adbArgs shell "chmod -R a+rX $tmp; run-as $pkgName sh -c 'rm -rf files/assets; mkdir -p files; cp -r $tmp files/assets'; rm -rf $tmp" | Out-Null
$check = & $adb @adbArgs shell "run-as $pkgName ls files/assets/campaign.json"
if ("$check" -notmatch 'campaign.json') { throw 'Asset copy into app storage failed (is the debuggable APK installed?).' }
Write-Host 'Assets pushed. Restart the game (force-stop first if it is open).'
