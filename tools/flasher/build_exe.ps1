# Builds tools\flasher\dist\RelayHub-Flasher.exe on any Windows 10/11 PC.
# Missing build tools are installed automatically (winget / official downloads):
#   Python 3.12, pip packages, arduino-cli + ESP32 core + ArduinoJson,
#   JDK 17 and the Android SDK (only for the Mobile-App/APK feature).
# Steps: firmware compile -> portal translations -> APK template -> PyInstaller EXE -> self-test
#
#   .\tools\flasher\build_exe.ps1            # full build
#   .\tools\flasher\build_exe.ps1 -SkipApk   # EXE without the APK builder (no Java/Android needed)
#
# The finished EXE needs nothing installed on the user's PC (only a USB driver, which
# Windows Update or the EXE's "Install USB driver" button provides).
param([switch]$SkipApk)

# 'Continue': native tools write progress to stderr, which PowerShell 5.1 would turn
# into terminating errors. Failures are detected through $LASTEXITCODE instead.
$ErrorActionPreference = 'Continue'
$ProgressPreference = 'SilentlyContinue'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$repo = Resolve-Path (Join-Path $here '..\..')
$sketch = Join-Path $repo 'firmware\relay_node'
$fwBuild = Join-Path $here 'build\firmware'
$fwOut = Join-Path $here 'firmware_bin'
$esp32Url = 'https://espressif.github.io/arduino-esp32/package_esp32_index.json'

function Step($t) { Write-Host "`n== $t ==" -ForegroundColor Cyan }
function Fail($t) { Write-Host "ERROR: $t" -ForegroundColor Red; exit 1 }
function Refresh-Path {
    $env:Path = [Environment]::GetEnvironmentVariable('Path', 'Machine') + ';' + [Environment]::GetEnvironmentVariable('Path', 'User')
}
function Winget-Install($id) {
    if (-not (Get-Command winget -ErrorAction SilentlyContinue)) { Fail "winget not available - install '$id' manually" }
    Write-Host "Installing $id ..."
    winget install --id $id -e --silent --accept-package-agreements --accept-source-agreements | Out-Host
    Refresh-Path
}

# ---------------------------------------------------------------- Python
Step 'Python'
$py = Get-Command python -ErrorAction SilentlyContinue
$pyOk = $false
if ($py -and $py.Source -notlike '*WindowsApps*') {
    $v = & python -c "import sys;print(sys.version_info>=(3,10))" 2>$null
    $pyOk = ($v -eq 'True')
}
if (-not $pyOk) { Winget-Install 'Python.Python.3.12' }
& python --version
if ($LASTEXITCODE -ne 0) { Fail 'Python not usable - open a new terminal and run the script again' }
& python -m pip install --quiet --disable-pip-version-check -r (Join-Path $here 'requirements.txt')
if ($LASTEXITCODE -ne 0) { Fail 'pip install failed' }

# ---------------------------------------------------------------- arduino-cli + ESP32 core
Step 'arduino-cli'
$cli = (Get-Command arduino-cli -ErrorAction SilentlyContinue).Source
if (-not $cli) {
    $cands = @("$env:ProgramFiles\Arduino IDE\resources\app\lib\backend\resources\arduino-cli.exe",
               "$env:LOCALAPPDATA\Programs\Arduino IDE\resources\app\lib\backend\resources\arduino-cli.exe")
    $cli = $cands | Where-Object { Test-Path $_ } | Select-Object -First 1
}
if (-not $cli) {
    Winget-Install 'ArduinoSA.CLI'
    $cli = (Get-Command arduino-cli -ErrorAction SilentlyContinue).Source
    if (-not $cli) { $cli = Get-ChildItem "$env:ProgramFiles\Arduino CLI\arduino-cli.exe", "$env:LOCALAPPDATA\Microsoft\WinGet\Packages\*\arduino-cli.exe" -ErrorAction SilentlyContinue | Select-Object -First 1 -ExpandProperty FullName }
}
if (-not $cli) { Fail 'arduino-cli could not be installed' }
Write-Host "arduino-cli: $cli"
$cores = & $cli core list --additional-urls $esp32Url 2>$null | Out-String
if ($cores -notmatch 'esp32:esp32\s+3\.') {
    Write-Host 'Installing ESP32 board package (one time, ~500 MB) ...'
    & $cli core update-index --additional-urls $esp32Url | Out-Host
    & $cli core install 'esp32:esp32@3.3.2' --additional-urls $esp32Url | Out-Host
    if ($LASTEXITCODE -ne 0) { & $cli core install 'esp32:esp32' --additional-urls $esp32Url | Out-Host }
}
$libs = & $cli lib list 2>$null | Out-String
if ($libs -notmatch 'ArduinoJson\s+7\.') { & $cli lib install 'ArduinoJson@7.2.1' | Out-Host }

# ---------------------------------------------------------------- firmware
Step 'Portal translations + firmware'
& python (Join-Path $here 'gen_portal_i18n.py')
if ($LASTEXITCODE -ne 0) { Fail 'gen_portal_i18n.py failed' }
& $cli compile --fqbn esp32:esp32:esp32 --build-path $fwBuild $sketch
if ($LASTEXITCODE -ne 0) { Fail 'Firmware compile failed' }

$ino = Get-Content (Join-Path $sketch 'relay_node.ino') -Raw
$fwVersion = [regex]::Match($ino, '#define FW_VERSION "([^"]+)"').Groups[1].Value
$cfgFile = Join-Path $sketch 'config.h'
if (-not (Test-Path $cfgFile)) { $cfgFile = Join-Path $sketch 'config.example.h' }
$broker = [regex]::Match((Get-Content $cfgFile -Raw), '#define DEFAULT_BROKER "([^"]+)"').Groups[1].Value

if (Test-Path $fwOut) { Remove-Item -Recurse -Force $fwOut }
New-Item -ItemType Directory -Force $fwOut | Out-Null
$parts = @()
foreach ($line in Get-Content (Join-Path $fwBuild 'flash_args')) {
    $m = [regex]::Match($line.Trim(), '^(0x[0-9a-fA-F]+)\s+(\S+)$')
    if (-not $m.Success) { continue }
    $name = $m.Groups[2].Value -replace '^relay_node\.ino\.', ''
    if ($name -eq 'bin') { $name = 'app.bin' }   # relay_node.ino.bin -> app.bin
    Copy-Item (Join-Path $fwBuild $m.Groups[2].Value) (Join-Path $fwOut $name)
    $parts += [ordered]@{ offset = $m.Groups[1].Value; file = $name }
}
if ($parts.Count -lt 4) { Fail "Unexpected flash_args layout ($($parts.Count) parts)" }
$manifest = [ordered]@{ version = $fwVersion; chip = 'ESP32'; broker = $broker; built = (Get-Date -Format s); parts = $parts }
[System.IO.File]::WriteAllText((Join-Path $fwOut 'manifest.json'), ($manifest | ConvertTo-Json -Depth 4), (New-Object System.Text.UTF8Encoding($false)))
Write-Host "Firmware v$fwVersion bundled ($($parts.Count) images), broker $broker"

# ---------------------------------------------------------------- APK template (JDK + Android SDK)
if (-not $SkipApk) {
    Step 'Android app template'
    $jdk = $env:JAVA_HOME
    if (-not ($jdk -and (Test-Path "$jdk\bin\javac.exe"))) {
        $jdk = @("$env:ProgramFiles\Android\Android Studio\jbr") + (Get-ChildItem "$env:ProgramFiles\Microsoft\jdk-*", "$env:ProgramFiles\Eclipse Adoptium\jdk-*" -ErrorAction SilentlyContinue | ForEach-Object FullName) |
            Where-Object { Test-Path "$_\bin\javac.exe" } | Select-Object -First 1
    }
    if (-not $jdk) {
        Winget-Install 'Microsoft.OpenJDK.17'
        $jdk = Get-ChildItem "$env:ProgramFiles\Microsoft\jdk-17*" -ErrorAction SilentlyContinue | Select-Object -First 1 -ExpandProperty FullName
    }
    if (-not $jdk) { Fail 'JDK not found (use -SkipApk to build without the APK feature)' }
    $env:JAVA_HOME = $jdk

    $sdk = @($env:ANDROID_HOME, $env:ANDROID_SDK_ROOT, "$env:LOCALAPPDATA\Android\Sdk", 'D:\Sdk', 'C:\Android\Sdk') |
        Where-Object { $_ -and (Test-Path "$_\build-tools") } | Select-Object -First 1
    if (-not $sdk) { $sdk = "$env:LOCALAPPDATA\Android\Sdk" }
    $sdkm = Get-ChildItem "$sdk\cmdline-tools\*\bin\sdkmanager.bat" -ErrorAction SilentlyContinue | Select-Object -First 1 -ExpandProperty FullName
    $needPlat = -not (Test-Path "$sdk\platforms\android-35\android.jar")
    $needBt = -not (Get-ChildItem "$sdk\build-tools\*\aapt2.exe" -ErrorAction SilentlyContinue)
    if ($needPlat -or $needBt) {
        if (-not $sdkm) {
            Write-Host 'Downloading Android command-line tools (official, dl.google.com) ...'
            $zip = Join-Path $env:TEMP 'android-cmdline-tools.zip'
            Invoke-WebRequest 'https://dl.google.com/android/repository/commandlinetools-win-11076708_latest.zip' -OutFile $zip -UseBasicParsing
            $tmp = Join-Path $env:TEMP 'android-cmdline-tools'
            if (Test-Path $tmp) { Remove-Item -Recurse -Force $tmp }
            Expand-Archive $zip $tmp
            New-Item -ItemType Directory -Force "$sdk\cmdline-tools" | Out-Null
            if (Test-Path "$sdk\cmdline-tools\latest") { Remove-Item -Recurse -Force "$sdk\cmdline-tools\latest" }
            Move-Item "$tmp\cmdline-tools" "$sdk\cmdline-tools\latest"
            $sdkm = "$sdk\cmdline-tools\latest\bin\sdkmanager.bat"
        }
        Write-Host 'Installing Android platform 35 + build-tools 35 (accepting the SDK licences) ...'
        ("y`n" * 20) | & $sdkm --sdk_root=$sdk --licenses | Out-Null
        & $sdkm --sdk_root=$sdk 'platforms;android-35' 'build-tools;35.0.0' | Out-Host
    }
    $env:ANDROID_HOME = $sdk
    & python (Join-Path $here 'build_template.py')
    if ($LASTEXITCODE -ne 0) { Fail 'APK template build failed (use -SkipApk to build without it)' }
} elseif (Test-Path (Join-Path $here 'apk_template')) {
    Remove-Item -Recurse -Force (Join-Path $here 'apk_template')
}

# ---------------------------------------------------------------- EXE
Step 'EXE'
Push-Location $here
# Fresh work folder every build: antivirus / indexer often keeps the old one
# locked, which makes PyInstaller's --clean fail with "Access is denied".
$work = Join-Path $env:TEMP ("rhf-pyi-" + [guid]::NewGuid().ToString('N').Substring(0, 8))
try {
    $data = @('--add-data', "$($fwOut);firmware_bin", '--add-data', "$(Join-Path $here 'locales');locales")
    if (Test-Path (Join-Path $here 'apk_template')) { $data += @('--add-data', "$(Join-Path $here 'apk_template');apk_template") }
    if (Test-Path (Join-Path $here 'drivers')) { $data += @('--add-data', "$(Join-Path $here 'drivers');drivers") }   # optional offline USB drivers
    & python -m PyInstaller --noconfirm --onefile --windowed --name RelayHub-Flasher @data `
        --collect-all esptool --collect-all esp_pylib --collect-submodules serial `
        --hidden-import intelhex --hidden-import qrcode --hidden-import PIL.Image `
        --distpath dist --workpath $work --specpath $work relayhub_flasher.py
    if ($LASTEXITCODE -ne 0) { Fail 'PyInstaller failed' }
    Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue
    $exe = Join-Path $here 'dist\RelayHub-Flasher.exe'
    $p = Start-Process $exe -ArgumentList '--selftest' -Wait -PassThru
    $report = Get-Content (Join-Path $env:TEMP 'relayhub-flasher-selftest.txt') -Raw -ErrorAction SilentlyContinue
    Write-Host "Self-test: $report"
    $apkOk = $SkipApk -or ($report -match 'apk=built')
    if (-not $apkOk -or ($report -notmatch 'manifest=True')) { Fail "Self-test of the EXE failed" }
    Get-ChildItem $here -Filter 'USER_MANUAL*.md' | Copy-Item -Destination (Join-Path $here 'dist') -Force
    Write-Host "`nOK -> $exe" -ForegroundColor Green
} finally { Pop-Location }
