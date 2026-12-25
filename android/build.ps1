# Builds Howl for Android with the Android SDK and a JDK alone: no Gradle, and nothing is downloaded.
#   .\android\build.ps1                      tests, then build\android\Howl.apk signed with a throwaway key
#   .\android\build.ps1 -Key <folder>        signed with the release key in that folder (made if missing)
param([string]$Key, [string]$Version = '1.0.0', [int]$Code = 1)
$ErrorActionPreference = 'Stop'

function Invoke-Tool([string]$Exe, [string[]]$Arguments) {
    & $Exe @Arguments
    if ($LASTEXITCODE) { throw "$(Split-Path $Exe -Leaf) failed with $LASTEXITCODE" }
}
function Find-Newest([string[]]$Patterns) {
    $found = Get-Item $Patterns -ErrorAction SilentlyContinue | Sort-Object { [version]($_.Name -replace '[^0-9.]', '' -replace '^(\d+)$', '$1.0') } | Select-Object -Last 1
    if (!$found) { throw "Not found: $($Patterns -join ', ')" }
    $found.FullName
}

$repo = Split-Path $PSScriptRoot
$out = Join-Path $repo 'build\android'
$sdks = @($env:ANDROID_HOME, "$env:LOCALAPPDATA\Android\Sdk", "${env:ProgramFiles(x86)}\Android\android-sdk") | Where-Object { $_ -and (Test-Path $_) }
$tools = Find-Newest ($sdks | ForEach-Object { "$_\build-tools\*" })
$platform = Find-Newest ($sdks | ForEach-Object { "$_\platforms\android-36" })
$jdk = if ($env:JAVA_HOME) { $env:JAVA_HOME } else { Find-Newest "$env:ProgramFiles\Android\openjdk\jdk-*", "$env:ProgramFiles\Microsoft\jdk-*", "$env:ProgramFiles\Java\jdk-*" }
$java = "$jdk\bin\java.exe"; $javac = "$jdk\bin\javac.exe"

if (Test-Path $out) { Remove-Item $out -Recurse -Force }
foreach ($d in 'gen', 'classes', 'tests', 'dex', 'assets', 'res') { New-Item -ItemType Directory -Force "$out\$d" | Out-Null }

# The parts without a screen are tested here, on the computer.
$plain = 'Suffixes', 'Address', 'Filter', 'Version' | ForEach-Object { "$PSScriptRoot\src\io\github\howlui\browser\$_.java" }
Invoke-Tool $javac (@('--release', '11', '-encoding', 'UTF-8', '-d', "$out\tests") + $plain + "$PSScriptRoot\test\io\github\howlui\browser\Tests.java")
Invoke-Tool $java '-cp', "$out\tests", 'io.github.howlui.browser.Tests', "$repo\resources\lists"

# Pictures and lists are shared with Howl for Windows.
Copy-Item "$PSScriptRoot\res\*" "$out\res" -Recurse
New-Item -ItemType Directory -Force "$out\res\drawable-nodpi" | Out-Null
foreach ($art in 'howl', 'duckduckgo', 'brave', 'startpage', 'google', 'bing') { Copy-Item "$repo\resources\art\$art.png" "$out\res\drawable-nodpi" }
foreach ($list in 'easylist.txt', 'easyprivacy.txt', 'public_suffix_list.dat') { Copy-Item "$repo\resources\lists\$list" "$out\assets" }

Invoke-Tool "$tools\aapt2.exe" 'compile', '--dir', "$out\res", '-o', "$out\res.zip"
Invoke-Tool "$tools\aapt2.exe" 'link', '-o', "$out\base.apk", '-I', "$platform\android.jar", '--manifest', "$PSScriptRoot\AndroidManifest.xml", '--java', "$out\gen",
    '-A', "$out\assets", '--min-sdk-version', '29', '--target-sdk-version', '36', '--version-code', "$Code", '--version-name', $Version, "$out\res.zip"

$sources = Get-ChildItem "$PSScriptRoot\src", "$out\gen" -Recurse -Filter *.java | ForEach-Object FullName
Invoke-Tool $javac (@('-source', '8', '-target', '8', '-Xlint:-options', '-encoding', 'UTF-8', '-bootclasspath', "$platform\android.jar;$tools\core-lambda-stubs.jar", '-d', "$out\classes") + $sources)
$classes = Get-ChildItem "$out\classes" -Recurse -Filter *.class | ForEach-Object FullName
Set-Content "$out\classes.txt" $classes -Encoding ascii
Invoke-Tool $java '-cp', "$tools\lib\d8.jar", 'com.android.tools.r8.D8', '--release', '--min-api', '29', '--lib', "$platform\android.jar", '--output', "$out\dex", "@$out\classes.txt"

Copy-Item "$out\base.apk" "$out\unsigned.apk"
Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
$zip = [IO.Compression.ZipFile]::Open("$out\unsigned.apk", 'Update')
foreach ($dex in Get-ChildItem "$out\dex" -Filter *.dex) { [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile($zip, $dex.FullName, $dex.Name) }
$zip.Dispose()
Invoke-Tool "$tools\zipalign.exe" '-f', '-P', '16', '4', "$out\unsigned.apk", "$out\aligned.apk"

# Android installs an update only when it is signed with the same key as the version before it.
$folder = if ($Key) { $Key } else { "$out\key" }
$store = "$folder\howl-android.p12"; $password = "$folder\password.txt"
if (!(Test-Path $store)) {
    New-Item -ItemType Directory -Force $folder | Out-Null
    $bytes = New-Object byte[] 24
    [Security.Cryptography.RandomNumberGenerator]::Create().GetBytes($bytes)
    [IO.File]::WriteAllText($password, ([BitConverter]::ToString($bytes) -replace '-').ToLower())
    # keytool writes its progress to stderr, which Windows PowerShell would take for a failure.
    $ErrorActionPreference = 'Continue'
    & "$jdk\bin\keytool.exe" -genkeypair -keystore $store -storetype PKCS12 -storepass:file $password -alias howl -keyalg RSA -keysize 4096 -validity 18250 -dname 'CN=Howl Browser' 2>$null
    $ErrorActionPreference = 'Stop'
    if ($LASTEXITCODE) { throw 'keytool failed' }
}
Invoke-Tool $java '-jar', "$tools\lib\apksigner.jar", 'sign', '--ks', $store, '--ks-pass', "file:$password", '--ks-key-alias', 'howl', '--out', "$out\Howl.apk", "$out\aligned.apk"
Invoke-Tool $java '-jar', "$tools\lib\apksigner.jar", 'verify', '--print-certs', "$out\Howl.apk"
Get-Item "$out\Howl.apk" | Select-Object FullName, Length
