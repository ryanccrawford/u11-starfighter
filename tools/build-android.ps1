# Builds the Android (arm64-v8a) APK without Gradle: CMake + NDK for libshooter.so, javac + d8 for the
# tiny MainActivity, aapt2/aapt for packaging, zipalign + apksigner (debug keystore) for signing.
# Output: out\android\u11-starfighter.apk. Assets are NOT packaged; see tools\push-assets-android.ps1.
#
#   powershell -File tools\build-android.ps1 [-Configuration Release|Debug] [-Install]
param(
    [ValidateSet('Debug', 'Release')]
    [string]$Configuration = 'Release',
    [switch]$Install,
    # arm64-v8a = Pixel (the real target). x86_64 is only for the Android emulator on this PC.
    [ValidateSet('arm64-v8a', 'x86_64')]
    [string]$Abi = 'arm64-v8a'
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$sdk = if ($env:ANDROID_HOME) { $env:ANDROID_HOME } else { Join-Path $env:LOCALAPPDATA 'Android\Sdk' }
$ndk = if ($env:ANDROID_NDK_HOME) { $env:ANDROID_NDK_HOME } else {
    (Get-ChildItem (Join-Path $sdk 'ndk') -Directory | Sort-Object Name -Descending | Select-Object -First 1).FullName }
$bt = (Get-ChildItem (Join-Path $sdk 'build-tools') -Directory | Sort-Object { [version]($_.Name -replace '[^\d\.].*$', '') } -Descending | Select-Object -First 1).FullName
$platform = (Get-ChildItem (Join-Path $sdk 'platforms') -Directory | Where-Object Name -match '^android-\d+$' | Sort-Object { [int]($_.Name -replace '\D', '') } -Descending | Select-Object -First 1).FullName
$androidJar = Join-Path $platform 'android.jar'
$adb = Join-Path $sdk 'platform-tools\adb.exe'
$cmake = (Get-Command cmake -ErrorAction SilentlyContinue).Source
if (-not $cmake) { $cmake = 'C:\Program Files\CMake\bin\cmake.exe' }
$ninja = (Get-Command ninja -ErrorAction SilentlyContinue).Source
foreach ($p in @($ndk, $bt, $androidJar, $cmake, $ninja)) { if (-not $p -or -not (Test-Path $p)) { throw "Missing build tool: $p" } }
Write-Host "NDK $ndk`nbuild-tools $bt`nplatform $platform"

$out = Join-Path $root 'out\android'
$native = Join-Path $out ("native-$Abi")
$stage = Join-Path $out 'stage'
New-Item -ItemType Directory -Force $out | Out-Null

# ---- native library
& $cmake -S $root -B $native -G Ninja "-DCMAKE_MAKE_PROGRAM=$ninja" `
    "-DCMAKE_TOOLCHAIN_FILE=$ndk\build\cmake\android.toolchain.cmake" `
    "-DANDROID_ABI=$Abi" -DANDROID_PLATFORM=android-30 -DANDROID_SUPPORT_FLEXIBLE_PAGE_SIZES=ON `
    "-DCMAKE_BUILD_TYPE=$Configuration"
if ($LASTEXITCODE -ne 0) { throw 'Android CMake configure failed.' }
& $cmake --build $native --parallel
if ($LASTEXITCODE -ne 0) { throw 'Android CMake build failed.' }
$so = Join-Path $native 'libshooter.so'
if (-not (Test-Path $so)) { throw "No $so produced." }

# ---- java + dex
if (Test-Path $stage) { Remove-Item $stage -Recurse -Force }
New-Item -ItemType Directory -Force "$stage\classes", "$stage\dex", "$stage\lib\$Abi" | Out-Null
$javac = if ($env:JAVA_HOME) { Join-Path $env:JAVA_HOME 'bin\javac.exe' } else { 'javac' }
& $javac --release 11 -classpath $androidJar -d "$stage\classes" (Get-ChildItem (Join-Path $root 'android\java') -Recurse -Filter *.java).FullName
if ($LASTEXITCODE -ne 0) { throw 'javac failed.' }
$classes = (Get-ChildItem "$stage\classes" -Recurse -Filter *.class).FullName
& (Join-Path $bt 'd8.bat') --release --min-api 30 --lib $androidJar --output "$stage\dex" $classes
if ($LASTEXITCODE -ne 0) { throw 'd8 failed.' }

# ---- package
$base = Join-Path $stage 'base.apk'
& (Join-Path $bt 'aapt2.exe') link -o $base --manifest (Join-Path $root 'android\AndroidManifest.xml') -I $androidJar --min-sdk-version 30 --target-sdk-version 35
if ($LASTEXITCODE -ne 0) { throw 'aapt2 link failed.' }
Copy-Item "$stage\dex\classes.dex" "$stage\classes.dex"
Copy-Item $so "$stage\lib\$Abi\libshooter.so"
Push-Location $stage
try { & (Join-Path $bt 'aapt.exe') add $base classes.dex "lib/$Abi/libshooter.so" | Out-Null; if ($LASTEXITCODE -ne 0) { throw 'aapt add failed.' } } finally { Pop-Location }

# ---- align + sign (debug keystore, generated once, never committed: out\ is gitignored)
$aligned = Join-Path $stage 'aligned.apk'
& (Join-Path $bt 'zipalign.exe') -f -P 16 4 $base $aligned
if ($LASTEXITCODE -ne 0) { throw 'zipalign failed.' }
$ks = Join-Path $out 'debug.keystore'
if (-not (Test-Path $ks)) {
    $keytool = if ($env:JAVA_HOME) { Join-Path $env:JAVA_HOME 'bin\keytool.exe' } else { 'keytool' }
    & $keytool -genkeypair -keystore $ks -storepass android -keypass android -alias u11debug -keyalg RSA -keysize 2048 -validity 10000 -dname 'CN=U11 Starfighter Debug'
    if ($LASTEXITCODE -ne 0) { throw 'keytool failed.' }
}
$apk = Join-Path $out $(if ($Abi -eq 'arm64-v8a') { 'u11-starfighter.apk' } else { "u11-starfighter-$Abi.apk" })
& (Join-Path $bt 'apksigner.bat') sign --ks $ks --ks-pass pass:android --key-pass pass:android --ks-key-alias u11debug --out $apk $aligned
if ($LASTEXITCODE -ne 0) { throw 'apksigner failed.' }
Write-Host "Android build ready: $apk ($([math]::Round((Get-Item $apk).Length / 1MB, 1)) MB)"

if ($Install) {
    & $adb install -r $apk
    if ($LASTEXITCODE -ne 0) { throw 'adb install failed.' }
}
