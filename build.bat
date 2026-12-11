@echo off
setlocal EnableExtensions
chcp 65001 >nul 2>&1
set "AMR_BAT_SELF=%~f0"
set "AMR_PROJECT_DIR=%~dp0"
powershell -NoLogo -NoProfile -ExecutionPolicy Bypass -Command "$m = '#---' + 'PS-START---'; $raw = [System.IO.File]::ReadAllText($env:AMR_BAT_SELF, [System.Text.Encoding]::UTF8); $idx = $raw.IndexOf($m); if ($idx -lt 0) { throw 'Build script body missing.' }; $code = $raw.Substring($idx + $m.Length); & ([ScriptBlock]::Create($code)); exit $LASTEXITCODE"
set "EC=%ERRORLEVEL%"
echo.
pause
exit /b %EC%
#---PS-START---
$ErrorActionPreference = 'Stop'

$ProjectDir = $env:AMR_PROJECT_DIR.TrimEnd('\')
Set-Location -LiteralPath $ProjectDir

$BuildDir = Join-Path $ProjectDir 'out\release'
$DistDir  = Join-Path $ProjectDir 'dist'
$LogDir   = Join-Path $ProjectDir 'logs'
New-Item -ItemType Directory -Force -Path $LogDir | Out-Null

$Ts       = Get-Date -Format 'yyyy-MM-dd_HH-mm-ss'
$LogFile  = Join-Path $LogDir "build_$Ts.log"
$LastLog  = Join-Path $LogDir 'last_build.log'
$CrashLog = Join-Path $LogDir 'last_crash.log'
$Step     = '0_init'

function Write-Log {
    param([string]$Message = '')
    Write-Host $Message
    Add-Content -LiteralPath $LogFile -Value $Message -Encoding UTF8
}

function Invoke-Logged {
    param(
        [Parameter(Mandatory = $true)][string]$FilePath,
        [string[]]$Arguments = @()
    )
    Write-Log ("  > `"{0}`" {1}" -f $FilePath, ($Arguments -join ' '))
    $prevEAP = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        & $FilePath @Arguments 2>&1 | ForEach-Object {
            $line = $_.ToString()
            Write-Host $line
            Add-Content -LiteralPath $LogFile -Value $line -Encoding UTF8
        }
        $code = $LASTEXITCODE
    } finally {
        $ErrorActionPreference = $prevEAP
    }
    if ($code -ne 0) {
        throw "Command failed with exit code ${code}: $FilePath $($Arguments -join ' ')"
    }
}

try {
    Write-Log '============================================================================'
    Write-Log ' AnimationMotionRevolution - Automated Flat-Rim x64 Build & Package'
    Write-Log '============================================================================'
    Write-Log (" Timestamp:   {0}" -f (Get-Date -Format 'dd.MM.yyyy HH:mm:ss'))
    Write-Log (" Project Dir: {0}" -f $ProjectDir)

    if (-not (Test-Path -LiteralPath (Join-Path $ProjectDir 'CMakeLists.txt'))) {
        throw "CMakeLists.txt wurde im Ordner '$ProjectDir' nicht gefunden. Bitte build.bat direkt in den Projektordner legen."
    }

    # ------------------------------------------------------------------------
    # [1/6] Locate Visual Studio & import MSVC x64 environment cleanly
    # ------------------------------------------------------------------------
    $Step = '1_vs_env'
    Write-Log ''
    Write-Log '[1/6] Initializing MSVC x64 environment...'

    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path -LiteralPath $vswhere)) {
        throw "vswhere.exe nicht gefunden unter: $vswhere"
    }
    $vsPath = (& $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath | Select-Object -First 1)
    if (-not $vsPath) {
        throw 'Visual Studio mit C++ x64 Desktop-Buildtools wurde nicht gefunden.'
    }
    $vsPath = $vsPath.Trim()
    $devCmd = Join-Path $vsPath 'Common7\Tools\VsDevCmd.bat'
    if (-not (Test-Path -LiteralPath $devCmd)) {
        $devCmd = Join-Path $vsPath 'VC\Auxiliary\Build\vcvars64.bat'
    }
    if (-not (Test-Path -LiteralPath $devCmd)) {
        throw "Weder VsDevCmd.bat noch vcvars64.bat gefunden unter: $vsPath"
    }

    Write-Log ("      VS Path: {0}" -f $vsPath)
    $initCmd = if ($devCmd -like '*VsDevCmd.bat') { "`"$devCmd`" -arch=x64 -host_arch=x64 >nul 2>&1 && set" } else { "`"$devCmd`" >nul 2>&1 && set" }
    $envLines = & cmd.exe /d /s /c $initCmd
    if ($LASTEXITCODE -ne 0) {
        throw "MSVC-Umgebung konnte nicht ueber '$devCmd' geladen werden (ExitCode=$LASTEXITCODE)."
    }
    foreach ($line in $envLines) {
        $idx = $line.IndexOf('=')
        if ($idx -gt 0) {
            [Environment]::SetEnvironmentVariable($line.Substring(0, $idx), $line.Substring($idx + 1), 'Process')
        }
    }
    Write-Log '[1/6] MSVC x64 toolchain ready.'

    # ------------------------------------------------------------------------
    # [2/6] Resolve _toolchain, CMake, Ninja, vcpkg, Git & pinned CommonLib
    # ------------------------------------------------------------------------
    $Step = '2_tools'
    Write-Log '[2/6] Resolving build tools & dependencies...'

    $toolchainCandidates = @(
        (Join-Path (Split-Path -Parent $ProjectDir) '_toolchain'),
        'C:\Users\DeadOnKeyboard\Desktop\Skyrim fixes\_toolchain',
        'F:\Skyrim fixes\_toolchain'
    )
    $toolchainRoot = $null
    foreach ($cand in $toolchainCandidates) {
        if ($cand -and (Test-Path -LiteralPath $cand)) {
            $toolchainRoot = (Resolve-Path -LiteralPath $cand).Path
            break
        }
    }

    $extraPaths = New-Object System.Collections.Generic.List[string]
    if ($toolchainRoot) {
        Write-Log ("      Toolchain:       {0}" -f $toolchainRoot)
        $cmakeBins = @()
        if (Test-Path -LiteralPath (Join-Path $toolchainRoot 'cmake\bin\cmake.exe')) {
            $cmakeBins += (Join-Path $toolchainRoot 'cmake\bin')
        }
        Get-ChildItem -LiteralPath $toolchainRoot -Directory -Filter 'cmake-*' -ErrorAction SilentlyContinue | ForEach-Object {
            if (Test-Path -LiteralPath (Join-Path $_.FullName 'bin\cmake.exe')) {
                $cmakeBins += (Join-Path $_.FullName 'bin')
            }
            Get-ChildItem -LiteralPath $_.FullName -Directory -Filter 'cmake-*' -ErrorAction SilentlyContinue | ForEach-Object {
                if (Test-Path -LiteralPath (Join-Path $_.FullName 'bin\cmake.exe')) {
                    $cmakeBins += (Join-Path $_.FullName 'bin')
                }
            }
        }
        foreach ($b in $cmakeBins) { $extraPaths.Add($b) }

        if (Test-Path -LiteralPath (Join-Path $toolchainRoot 'ninja\ninja.exe')) {
            $extraPaths.Add((Join-Path $toolchainRoot 'ninja'))
        }
        Get-ChildItem -LiteralPath $toolchainRoot -Directory -Filter 'ninja-*' -ErrorAction SilentlyContinue | ForEach-Object {
            if (Test-Path -LiteralPath (Join-Path $_.FullName 'ninja.exe')) {
                $extraPaths.Add($_.FullName)
            }
        }

        $tcVcpkg = Join-Path $toolchainRoot 'vcpkg'
        if (Test-Path -LiteralPath (Join-Path $tcVcpkg 'scripts\buildsystems\vcpkg.cmake')) {
            $env:VCPKG_ROOT = $tcVcpkg
        }
        $tcDownloads = Join-Path $toolchainRoot 'vcpkg-downloads'
        if (Test-Path -LiteralPath $tcDownloads) { $env:VCPKG_DOWNLOADS = $tcDownloads }
        $tcBinCache = Join-Path $toolchainRoot 'vcpkg-binary-cache'
        if (Test-Path -LiteralPath $tcBinCache) { $env:VCPKG_DEFAULT_BINARY_CACHE = $tcBinCache }
    }

    $vsNinja = Join-Path $vsPath 'Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja'
    if (Test-Path -LiteralPath (Join-Path $vsNinja 'ninja.exe')) { $extraPaths.Add($vsNinja) }
    $vsCmake = Join-Path $vsPath 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin'
    if (Test-Path -LiteralPath (Join-Path $vsCmake 'cmake.exe')) { $extraPaths.Add($vsCmake) }
    if (Test-Path -LiteralPath 'C:\Program Files\Git\cmd\git.exe') { $extraPaths.Add('C:\Program Files\Git\cmd') }

    if ($extraPaths.Count -gt 0) {
        $env:PATH = (($extraPaths | Select-Object -Unique) -join ';') + ';' + $env:PATH
    }

    if (-not $env:VCPKG_ROOT -or -not (Test-Path -LiteralPath (Join-Path $env:VCPKG_ROOT 'scripts\buildsystems\vcpkg.cmake'))) {
        throw "VCPKG_ROOT nicht gefunden oder unvollstaendig ('$($env:VCPKG_ROOT)')."
    }

    $cmakeCmd = Get-Command cmake.exe -ErrorAction SilentlyContinue
    if (-not $cmakeCmd) { throw 'cmake.exe wurde nicht gefunden.' }
    $ctestCmd = Get-Command ctest.exe -ErrorAction SilentlyContinue
    if (-not $ctestCmd) { throw 'ctest.exe wurde nicht gefunden.' }
    $ninjaCmd = Get-Command ninja.exe -ErrorAction SilentlyContinue
    if (-not $ninjaCmd) { throw 'ninja.exe wurde nicht gefunden.' }
    $gitCmd = Get-Command git.exe -ErrorAction SilentlyContinue
    if (-not $gitCmd) { throw 'git.exe wurde nicht gefunden.' }

    $cmakeText = Get-Content -LiteralPath (Join-Path $ProjectDir 'CMakeLists.txt') -Raw -Encoding UTF8
    $version = '1.5.5.3'
    if ($cmakeText -match '(?s)project\s*\(.*?VERSION\s+([0-9]+(?:\.[0-9]+)+)') {
        $version = $Matches[1]
    }
    $reqClibRev = $null
    if ($cmakeText -match 'AMR_COMMONLIB_REVISION\s+"([0-9a-f]+)"') {
        $reqClibRev = $Matches[1]
    }

    if (-not $env:SKSE_COMMONLIB_SOURCE_ROOT -and $toolchainRoot) {
        $localClib = Join-Path $toolchainRoot 'CommonLibSSE-NG-v19.0.0'
        if (Test-Path -LiteralPath (Join-Path $localClib 'CMakeLists.txt')) {
            $localRev = (& $gitCmd.Source -C $localClib rev-parse HEAD 2>$null | Select-Object -First 1)
            if ($localRev -and $reqClibRev -and ($localRev.Trim().ToLowerInvariant() -eq $reqClibRev.ToLowerInvariant())) {
                $env:SKSE_COMMONLIB_SOURCE_ROOT = $localClib
            }
        }
    }

    Write-Log ("      Version:         {0}" -f $version)
    Write-Log ("      CMake:           {0}" -f $cmakeCmd.Source)
    Write-Log ("      Ninja:           {0}" -f $ninjaCmd.Source)
    Write-Log ("      vcpkg:           {0}" -f $env:VCPKG_ROOT)
    if ($env:SKSE_COMMONLIB_SOURCE_ROOT) {
        Write-Log ("      CommonLibSSE-NG: {0} (local pinned checkout)" -f $env:SKSE_COMMONLIB_SOURCE_ROOT)
    } else {
        Write-Log '      CommonLibSSE-NG: auto-clone pinned v19.0.0 into out\release\_deps'
    }

    # ------------------------------------------------------------------------
    # [3/6] Configure CMake preset (release)
    # ------------------------------------------------------------------------
    $Step = '3_cmake_configure'
    Write-Log ''
    Write-Log '[3/6] Configuring CMake preset (release)...'
    Invoke-Logged -FilePath $cmakeCmd.Source -Arguments @('--preset', 'release')

    # ------------------------------------------------------------------------
    # [4/6] Build AnimationMotionRevolution & amr_regression_tests
    # ------------------------------------------------------------------------
    $Step = '4_cmake_build'
    Write-Log ''
    Write-Log '[4/6] Building AnimationMotionRevolution & amr_regression_tests...'
    Invoke-Logged -FilePath $cmakeCmd.Source -Arguments @('--build', '--preset', 'release', '--parallel')

    # ------------------------------------------------------------------------
    # [5/6] Run CTest regression suite & verify DLL/PDB identity
    # ------------------------------------------------------------------------
    $Step = '5_ctest'
    Write-Log ''
    Write-Log '[5/6] Running offline regression tests (CTest)...'
    Invoke-Logged -FilePath $ctestCmd.Source -Arguments @('--test-dir', $BuildDir, '--output-on-failure')

    $verifyPy = Join-Path $ProjectDir 'scripts\verify_pdb.py'
    $dllPath  = Join-Path $BuildDir 'AnimationMotionRevolution.dll'
    $pdbPath  = Join-Path $BuildDir 'AnimationMotionRevolution.pdb'
    if ((Test-Path -LiteralPath $verifyPy) -and (Test-Path -LiteralPath $dllPath) -and (Test-Path -LiteralPath $pdbPath)) {
        $pyCmd = Get-Command python.exe -ErrorAction SilentlyContinue
        if ($pyCmd) {
            $Step = '5_verify_pdb'
            Write-Log '      Verifying DLL/PDB CodeView identity...'
            Invoke-Logged -FilePath $pyCmd.Source -Arguments @($verifyPy, $dllPath, $pdbPath)
        }
    }

    # ------------------------------------------------------------------------
    # [6/6] Package MO2/Vortex ready release ZIP in dist\
    # ------------------------------------------------------------------------
    $Step = '6_package'
    Write-Log ''
    Write-Log '[6/6] Packaging release archive into dist\...'

    if (-not (Test-Path -LiteralPath $dllPath)) {
        throw "AnimationMotionRevolution.dll wurde nicht gefunden unter: $dllPath"
    }

    New-Item -ItemType Directory -Force -Path $DistDir | Out-Null
    $stageDir   = Join-Path $DistDir "_stage_v$version"
    $pluginsDir = Join-Path $stageDir 'SKSE\Plugins'
    if (Test-Path -LiteralPath $stageDir) { Remove-Item -LiteralPath $stageDir -Recurse -Force }
    New-Item -ItemType Directory -Force -Path $pluginsDir | Out-Null

    Copy-Item -LiteralPath $dllPath -Destination $pluginsDir -Force
    if (Test-Path -LiteralPath $pdbPath) {
        Copy-Item -LiteralPath $pdbPath -Destination $pluginsDir -Force
    }
    $iniPath = Join-Path $ProjectDir 'config\AnimationMotionRevolution.ini'
    if (Test-Path -LiteralPath $iniPath) {
        Copy-Item -LiteralPath $iniPath -Destination $pluginsDir -Force
    }

    $outZip = Join-Path $DistDir "AnimationMotionRevolution-v$version-FlatRim.zip"
    if (Test-Path -LiteralPath $outZip) { Remove-Item -LiteralPath $outZip -Force }
    Compress-Archive -Path (Join-Path $stageDir '*') -DestinationPath $outZip -Force
    Remove-Item -LiteralPath $stageDir -Recurse -Force

    Write-Log ''
    Write-Log '============================================================================'
    Write-Log (" BUILD & PACKAGING SUCCESSFUL (v{0})" -f $version)
    Write-Log (" DLL: {0}" -f $dllPath)
    Write-Log (" ZIP: {0}" -f $outZip)
    Write-Log '============================================================================'
    Copy-Item -LiteralPath $LogFile -Destination $LastLog -Force
    exit 0
}
catch {
    Write-Log ''
    Write-Log '============================================================================'
    Write-Log (" BUILD FAILED at step: {0}" -f $Step)
    Write-Log (" Reason: {0}" -f $_.Exception.Message)
    Write-Log '============================================================================'
    if ($_.ScriptStackTrace) {
        Write-Log $_.ScriptStackTrace
    }
    Copy-Item -LiteralPath $LogFile -Destination $LastLog -Force -ErrorAction SilentlyContinue
    Copy-Item -LiteralPath $LogFile -Destination $CrashLog -Force -ErrorAction SilentlyContinue
    Write-Host ''
    Write-Host "[ERROR] Build fehlgeschlagen. Log gespeichert unter:"
    Write-Host "        $LogFile"
    Write-Host "        $CrashLog"
    exit 1
}
