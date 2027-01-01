$ErrorActionPreference = "Stop"
$PSNativeCommandUseErrorActionPreference = $true

$os = $args[0]
$use_qt5 = $args[1]
$webengine_viewer = $args[2]

echo "We are building for MS Windows."
echo "OS: $os; Qt5: $use_qt5; WebEngine: $webengine_viewer"

$old_pwd = $pwd.Path
$is_devbuild = $env:GITHUB_REF -notmatch '^refs/tags/[0-9]'
$devbuild_opt = if ($is_devbuild) { "ON" } else { "OFF" }

$7za = "$old_pwd\resources\scripts\7za\7za.exe"

$is_arm64 = $os -eq "windows-11-arm"
$msvc_arch = if ($is_arm64) { "arm64" } else { "x64" }

# Functions.
function Fetch-Latest-Release([string]$OrgRepo, [string]$NameRegex) {
  $releases_url = "https://api.github.com/repos/" + $OrgRepo + "/releases"
  $releases_req = Invoke-WebRequest -Uri "$releases_url" -Headers @{ "Authorization" = "Bearer $env:GITHUB_TOKEN" }
  $releases_json = $releases_req.Content | ConvertFrom-Json

  foreach ($releases_release in $releases_json)
  {
    $asset = $releases_release.assets | Where-Object {$_.name -match $NameRegex} | Select-Object

    If ($null -eq $asset) {
      continue
    }

    Add-Member -InputObject $asset -NotePropertyName "tag_name" -NotePropertyValue $releases_release.tag_name.Substring(1)
    Write-Host $asset
    return $asset
  }
}

function Test-MsvcRuntimeImports([string]$Stage, [string[]]$RuntimeFiles) {
  $exports = @{}
  foreach ($runtime in $RuntimeFiles) {
    $symbols = [System.Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
    $export_table = $false
    foreach ($line in (& dumpbin.exe /nologo /exports (Join-Path $Stage $runtime))) {
      if ($line -match '^\s+ordinal\s+hint\s+RVA\s+name\s*$') {
        $export_table = $true
      }
      elseif ($export_table -and $line -match '^\s+(\d+)\s+(?:[0-9a-f]+\s+)?(?:[0-9a-f]{8}\s+)?(\S+)(?:\s|$)') {
        [void]$symbols.Add("#$($Matches[1])")
        [void]$symbols.Add($Matches[2])
      }
    }
    if ($symbols.Count -eq 0) {
      throw "No exports found in staged MSVC runtime '$runtime'."
    }
    $exports[$runtime] = $symbols
  }

  $binaries = Get-ChildItem -LiteralPath $Stage -File -Recurse |
    Where-Object { $_.Extension -in @('.dll', '.exe') }
  foreach ($binary in $binaries) {
    $runtime = $null
    foreach ($line in (& dumpbin.exe /nologo /imports $binary.FullName)) {
      if ($line -match '^\s+Summary\s*$') {
        break
      }
      elseif ($line -match '^ {4}(\S+\.dll)\s*$') {
        $dependency = $Matches[1]
        $runtime = $null
        if ($dependency -match '^(msvcp|msvcr|vcruntime|concrt|vccorlib|vcomp)\d[\w]*\.dll$') {
          if (!$exports.ContainsKey($dependency)) {
            throw "'$($binary.FullName)' requires MSVC runtime '$dependency', which is missing from '$Stage'."
          }
          $runtime = $dependency
        }
      }
      elseif ($runtime) {
        $symbol = $null
        if ($line -match '^\s+(?:[0-9a-f]+\s+)?Ordinal\s+(\d+)\s*$') {
          $symbol = "#$($Matches[1])"
        }
        elseif ($line -match '^\s+[0-9a-f]+\s+(\S+)\s*$') {
          $symbol = $Matches[1]
        }
        if ($symbol -and !$exports[$runtime].Contains($symbol)) {
          throw "'$($binary.FullName)' imports '$symbol' from '$runtime', but the staged DLL does not export it."
        }
      }
    }
  }
}

# Prepare environment.
Install-Module Pscx -Scope CurrentUser -AllowClobber -Force
Install-Module VSSetup -Scope CurrentUser -AllowClobber -Force
if ($is_arm64) {
  # GitHub's Windows Arm64 image has a newer Visual Studio.
  $vs_version = '[17.0,)'
  $vs_tools = 'Microsoft.VisualStudio.Component.VC.Tools.ARM64'
  $vcvars = 'vcvarsarm64.bat'
}
else {
  $vs_version = '[17.0,18.0)'
  $vs_tools = 'Microsoft.VisualStudio.Component.VC.Tools.x86.x64'
  $vcvars = 'vcvars64.bat'
}
$vs = Get-VSSetupInstance | Select-VSSetupInstance -Version $vs_version -Latest -Product '*' -Require $vs_tools
if (!$vs) {
  throw "Visual Studio $vs_version with the $msvc_arch C++ tools is required."
}
Invoke-BatchFile -Path (Join-Path $vs.InstallationPath "VC\Auxiliary\Build\$vcvars")
if (!$env:VCToolsVersion -or $env:VSCMD_ARG_TGT_ARCH -ne $msvc_arch) {
  throw "Expected an $msvc_arch MSVC toolset, found '$env:VCToolsVersion' for '$env:VSCMD_ARG_TGT_ARCH'."
}
if (!$env:VCToolsRedistDir) {
  throw 'The selected Visual Studio toolset did not provide VCToolsRedistDir.'
}
$msvc_toolset = [version]$env:VCToolsVersion.TrimEnd('\')
$msvc_redist = Join-Path $env:VCToolsRedistDir $msvc_arch
$msvc_crt_dirs = @(Get-ChildItem -LiteralPath $msvc_redist -Directory -Filter 'Microsoft.VC*.CRT')
if ($msvc_crt_dirs.Count -ne 1) {
  throw "Expected one release MSVC CRT directory in '$msvc_redist', found $($msvc_crt_dirs.Count)."
}
$msvc_crt_dir = $msvc_crt_dirs[0].FullName
$msvc_runtime_files = @('msvcp140.dll', 'msvcp140_1.dll', 'msvcp140_2.dll', 'vcruntime140.dll')
if (!$is_arm64) {
  # Arm64 code does not use this one.
  $msvc_runtime_files += 'vcruntime140_1.dll'
}
Write-Host "MSVC toolset: $msvc_toolset. MSVC runtime source: $msvc_crt_dir"

$AllProtocols = [System.Net.SecurityProtocolType]'Tls11,Tls12'
[System.Net.ServicePointManager]::SecurityProtocol = $AllProtocols
$ProgressPreference = 'SilentlyContinue'

# Get and prepare needed dependencies.
if ($use_qt5 -eq "ON") {
  $qt_version_base = "5.15"
  $qt_version = "5.15.19"

  $use_icu = "OFF"
  $use_libmpv = "OFF"
  $use_qtmultimedia = "ON"
  $use_xmpp = "OFF"
  $use_mariadb = "ON"

  $with_qt6 = "OFF"
}
else {
  $qt_version = "6.11.2"

  # Arm64 packages use the same media player and database as macOS ones.
  $use_icu = "ON"
  $use_libmpv = if ($is_arm64) { "OFF" } else { "ON" }
  $use_qtmultimedia = if ($is_arm64) { "ON" } else { "OFF" }
  $use_xmpp = "ON"
  $use_mariadb = if ($is_arm64) { "OFF" } else { "ON" }

  $with_qt6 = "ON"
}

$qt_host = if ($is_arm64) { "windows_arm64" } else { "windows" }
$qt_arch_base = if ($is_arm64) { "msvc2022_arm64" } else { "msvc2022_64" }
$is_qt_6 = $qt_version.StartsWith("6")
$qt_arch = "win64_" + $qt_arch_base

$maria_version = "11.8.8"
$maria_link = "https://archive.mariadb.org/mariadb-$maria_version/winx64-packages/mariadb-$maria_version-winx64.zip"
$maria_output = "maria.zip"

$cmake_arch = if ($is_arm64) { "arm64" } else { "x86_64" }
$cmake_asset = Fetch-Latest-Release -OrgRepo "Kitware/CMake" -NameRegex "cmake-.+-windows-$cmake_arch\.zip"
$cmake_version = $cmake_asset.tag_name
$cmake_link = $cmake_asset.browser_download_url
$cmake_output = "cmake.zip"

$zlib_asset = Fetch-Latest-Release -OrgRepo "madler/zlib" -NameRegex "zlib.+\.zip$"
$zlib_version = $zlib_asset.tag_name
$zlib_link = $zlib_asset.browser_download_url
$zlib_output = "zlib.zip"

if ($use_mariadb -eq "ON") {
  Invoke-WebRequest -Uri "$maria_link" -OutFile "$maria_output"
  & "$7za" x "$maria_output"
}

Invoke-WebRequest -Uri "$cmake_link" -OutFile "$cmake_output"
& "$7za" x "$cmake_output"

Invoke-WebRequest -Uri "$zlib_link" -OutFile "$zlib_output"
& "$7za" x "$zlib_output"

if ($use_libmpv -eq "ON") {
  $libmpv_link = Fetch-Latest-Release -OrgRepo "zhongfly/mpv-winbuild" -NameRegex "mpv-dev-x86_64-2.+7z" | Select-Object -ExpandProperty browser_download_url
  $libmpv_output = "mpv.zip"
  
  $ytdlp_link = Fetch-Latest-Release -OrgRepo "yt-dlp/yt-dlp" -NameRegex "yt-dlp.exe" | Select-Object -ExpandProperty browser_download_url
  $ytdlp_output = "yt-dlp.exe"

  Invoke-WebRequest -Uri "$libmpv_link" -OutFile "$libmpv_output"
  & "$7za" x "$libmpv_output" -ompv

  Invoke-WebRequest -Uri "$ytdlp_link" -OutFile "$ytdlp_output"
}

$cmake_path = "$old_pwd\cmake-$cmake_version-windows-$cmake_arch\bin\cmake.exe"
$zlib_path = "$old_pwd\zlib-$zlib_version"
$icu_path = "$old_pwd\resources\scripts\icu"
$vulkan_path = "$old_pwd\resources\scripts\vulkan"
$libmpv_path = "$old_pwd\mpv"
$ytdlp_path = "$old_pwd\$ytdlp_output"

if ($is_arm64) {
  # Same ICU version as the x64 one in the repository.
  $icu_link = "https://github.com/unicode-org/icu/releases/download/release-77-1/icu4c-77_1-WinARM64-MSVC2022.zip"
  $icu_output = "icu.zip"
  $icu_path = "$old_pwd\icu"

  Invoke-WebRequest -Uri "$icu_link" -OutFile "$icu_output"
  if ((Get-FileHash "$icu_output").Hash -ne "72E7A1BCF4396C193393D11C2F56EC703C68415D88366F30300DB38873F7C8E0") {
    throw "Unexpected checksum of '$icu_link'."
  }
  & "$7za" x "$icu_output" -oicu
  Rename-Item -Path "$icu_path\binARM64" -NewName "bin64"
  Rename-Item -Path "$icu_path\libARM64" -NewName "lib64"
}

# Download Qt itself.
$qt_path = "$old_pwd\qt"

# Install "aqtinstall" from its master branch to have latest code.
python -m pip install -U pip
python -m pip install -I git+https://github.com/miurahr/aqtinstall

if ($is_qt_6) {
  aqt install-qt -O "$qt_path" $qt_host desktop $qt_version $qt_arch -m qtimageformats qtmultimedia qt5compat qtwebengine qtwebchannel qtpositioning qtserialport
  aqt install-src -O "$qt_path" windows desktop $qt_version --archives qtbase
}
else {
  # Download Qt 5 and store in the same folder structure as Qt 6 from aqtinstall.
  $qt5_root_folder = "qt-$qt_version-dynamic-msvc2022-x86_64"
  $qt5_link = "https://github.com/martinrotter/qt-minimalistic-builds/releases/download/$qt_version/$qt5_root_folder.7z"
  $qt5_output = "qt5.zip"

  mkdir "$qt_path\$qt_version"
  cd "$qt_path\$qt_version"

  Invoke-WebRequest -Uri "$qt5_link" -OutFile "$qt5_output"
  & "$7za" x "$qt5_output"

  Rename-Item -Path "$qt5_root_folder" -NewName "$qt_arch_base"

  $qt5_src_root_folder = "qtbase-everywhere-src-$qt_version"
  $qt5_src_link = "https://download.qt.io/archive/qt/$qt_version_base/$qt_version/submodules/qtbase-everywhere-opensource-src-$qt_version.zip"
  $qt5_src_output = "qt5_src.zip"

  mkdir "Src"
  cd "Src"

  Invoke-WebRequest -Uri "$qt5_src_link" -OutFile "$qt5_src_output"
  & "$7za" x "$qt5_src_output"

  Rename-Item -Path "$qt5_src_root_folder" -NewName "qtbase"
}


$qt_qmake = "$qt_path\$qt_version\$qt_arch_base\bin\qmake.exe"
$env:PATH = "$qt_path\$qt_version\$qt_arch_base\bin\;" + $env:PATH

# Download openssl 3.x.
if ($is_arm64) {
  # Qt has no Arm64 package of OpenSSL, use the one from the GitHub image.
  $openssl_base_path = "$env:ProgramFiles\OpenSSL"
}
else {
  aqt install-tool -O "$qt_path" windows desktop tools_opensslv3_x64 qt.tools.opensslv3.win_x64
  $openssl_base_path = "$qt_path\Tools\OpenSSLv3\Win_x64"
}

# Build dependencies.

# MariaDB.
$maria_path = "$old_pwd\mariadb-$maria_version-winx64"
$qt_sqldrivers_path = "$qt_path\$qt_version\Src\qtbase\src\plugins\sqldrivers"

if ($use_mariadb -eq "ON") {
  cd "$qt_sqldrivers_path"

  if ($is_qt_6) {
    & $cmake_path -G Ninja -DCMAKE_BUILD_TYPE="Release" -DMySQL_INCLUDE_DIR="$maria_path\include\mysql" -DMySQL_LIBRARY="$maria_path\lib\libmariadb.lib"
    & $cmake_path --build .
  }
  else {
    & $qt_qmake -- MYSQL_INCDIR="$maria_path\include\mysql" MYSQL_LIBDIR="$maria_path\lib"
    nmake.exe sub-mysql
  }
}

# zlib
cd "$zlib_path"
nmake.exe -f "win32\Makefile.msc"

# qxmpp
$qxmpp_path = "$old_pwd\src\librssguard-xmpp\src\3rd-party\qxmpp"
$qxmpp_root = "$qxmpp_path-build"

if ($use_xmpp -eq "ON") {
  cd "$qxmpp_path"

  & "$cmake_path" "." -G Ninja -DCMAKE_BUILD_TYPE="RelWithDebInfo" -DCMAKE_VERBOSE_MAKEFILE="ON" -DBUILD_WITH_QT6="$with_qt6" -DBUILD_TESTING="OFF" -DBUILD_EXAMPLES="OFF" -DBUILD_DOCUMENTATION="OFF" -DWITH_PKGCONFIG="OFF"
  & "$cmake_path" --build .
  & "$cmake_path" --install . --prefix "$qxmpp_root"
}

# Build application.
cd "$old_pwd"
mkdir "rssguard-build"
cd "rssguard-build"

& "$cmake_path" ".." -G Ninja -DCMAKE_BUILD_TYPE="RelWithDebInfo" -DCMAKE_VERBOSE_MAKEFILE="ON" -DBUILD_WITH_QT6="$with_qt6" -DREVISION_FROM_GIT="$devbuild_opt" -DZLIB_ROOT="$zlib_path" -DENABLE_COMPRESSED_SITEMAP="ON" -DIS_DEVBUILD="$devbuild_opt" -DENABLE_ICU="$use_icu" -DICU_ROOT="$icu_path" -DENABLE_MEDIAPLAYER_LIBMPV="$use_libmpv" -DENABLE_MEDIAPLAYER_QTMULTIMEDIA="$use_qtmultimedia" -DLibMPV_ROOT="$libmpv_path" -DWEB_ARTICLE_VIEWER_WEBENGINE="$webengine_viewer" -DBUILD_XMPP_PLUGIN="$use_xmpp" -Dqxmpp_ROOT="$qxmpp_root" -DFEEDLY_CLIENT_ID="$env:FEEDLY_CLIENT_ID" -DFEEDLY_CLIENT_SECRET="$env:FEEDLY_CLIENT_SECRET"
& "$cmake_path" --build .
& "$cmake_path" --install . --prefix app

# Stage the app-local release runtime from the selected toolset.
foreach ($file in $msvc_runtime_files) {
  $runtime = Get-Item -LiteralPath (Join-Path $msvc_crt_dir $file)
  $version = $runtime.VersionInfo
  if ($version.FileMajorPart -ne $msvc_toolset.Major -or $version.FileMinorPart -ne $msvc_toolset.Minor -or
      !(& dumpbin.exe /nologo /headers $runtime.FullName | Select-String "machine \($msvc_arch\)" -Quiet)) {
    throw "Expected an $msvc_arch MSVC runtime for toolset $msvc_toolset at '$($runtime.FullName)', found '$($version.FileVersion)'."
  }
  Copy-Item -LiteralPath $runtime.FullName -Destination '.\app\'
  Write-Host "Staged $file $($version.FileVersion)"
}

cd "app"
windeployqt.exe --verbose 1 --no-compiler-runtime --no-translations --release "rssguard.exe" "rssguard.dll" "." ".\\plugins"
cd ".."

if ($webengine_viewer -eq "ON") {
# Copy some QtWebEngine files.
  Copy-Item -Path "$qt_path\$qt_version\$qt_arch_base\translations\qtwebengine_locales\*.pak" -Destination ".\app\translations\qtwebengine_locales\" -Verbose
}

# Copy OpenSSL.
if ($is_qt_6) {
  Copy-Item -Path "$qt_path\$qt_version\$qt_arch_base\plugins\tls\qopensslbackend.dll" -Destination ".\app\tls\" -Verbose
  Copy-Item -Path "$openssl_base_path\bin\libcrypto*.dll" -Destination ".\app\" -Verbose
  Copy-Item -Path "$openssl_base_path\bin\libssl*.dll" -Destination ".\app\" -Verbose
}
else {
  Copy-Item -Path "$qt_path\$qt_version\$qt_arch_base\bin\libcrypto*.dll" -Destination ".\app\" -Verbose
  Copy-Item -Path "$qt_path\$qt_version\$qt_arch_base\bin\libssl*.dll" -Destination ".\app\" -Verbose
}


if ($use_mariadb -eq "ON") {
  # Copy MySQL.
  Copy-Item -Path "$maria_path\lib\libmariadb.dll" -Destination ".\app\" -Verbose
  Copy-Item -Path "$qt_sqldrivers_path\plugins\sqldrivers\qsqlmysql.dll" -Destination ".\app\sqldrivers\" -Force -Verbose
}

# Copy zlib.
Copy-Item -Path "$zlib_path\zlib1.dll" -Destination ".\app\" -Verbose

if ($use_xmpp -eq "ON") {
  # Copy qxmpp.
  Copy-Item -Path "$qxmpp_root\bin\QXmpp*.dll" -Destination ".\app\" -Verbose
}

# Copy debug symbols always.
Copy-Item -Path ".\src\librssguard\rssguard.pdb" -Destination ".\app\" -Verbose

$plugins = Get-ChildItem -Path ".\src" -Directory | Where-Object { $_.Name -like "librssguard-*" }

foreach ($folder in $plugins) {
  $pdb_file = "*.pdb"
  $source_file = Join-Path $folder.FullName $pdb_file

  if (Test-Path $source_file) {
      Copy-Item -Path $source_file -Destination ".\app\plugins\" -Force -Verbose
  }
}

if ($use_icu -eq "ON") {
  # Copy ICU libs.
  Copy-Item -Path "$icu_path\bin64\icudt*.dll" -Destination ".\app\" -Verbose
  Copy-Item -Path "$icu_path\bin64\icuuc*.dll" -Destination ".\app\" -Verbose
}

if ($use_libmpv -eq "ON") {
  # Copy libmpv and yt-dlp.
  Copy-Item -Path "$libmpv_path\libmpv*.dll" -Destination ".\app\" -Verbose
  Copy-Item -Path "$ytdlp_path" -Destination ".\app\" -Verbose

  # Also copy Vulkan SDK library as it is (optionally) needed by libmpv.
  Copy-Item -Path "$vulkan_path\vulkan*.dll" -Destination ".\app\" -Verbose
}

# Remove unneeded files.
$unneeded_files = @(
  ".\app\imageformats\qpdf.dll"
  ".\app\sqldrivers\qsqlibase.dll"
  ".\app\sqldrivers\qsqlmimer.dll"
  ".\app\sqldrivers\qsqloci.dll"
  ".\app\sqldrivers\qsqlodbc.dll"
  ".\app\sqldrivers\qsqlpsql.dll"
)

foreach ($file in $unneeded_files) {
  if (Test-Path -LiteralPath $file -PathType Leaf) {
    Remove-Item -LiteralPath $file -Verbose
  }
}

Test-MsvcRuntimeImports -Stage '.\app' -RuntimeFiles $msvc_runtime_files
