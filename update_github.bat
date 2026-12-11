@echo off
setlocal EnableExtensions EnableDelayedExpansion
chcp 65001 >nul 2>&1

:: ============================================================================
::  AnimationMotionRevolution - GitHub Repo Sync & Release Automation
::  Default Repo: https://github.com/DeadOnKeyboard1/AnimationMotionRevolution
:: ============================================================================

set "PROJECT_DIR=%~dp0"
if "%PROJECT_DIR:~-1%"=="\" set "PROJECT_DIR=%PROJECT_DIR:~0,-1%"
cd /d "%PROJECT_DIR%" || exit /b 1

set "DEFAULT_REPO_SLUG=DeadOnKeyboard1/AnimationMotionRevolution"
set "BRANCH=main"
set "DIST_DIR=%PROJECT_DIR%\dist"
set "LOG_DIR=%PROJECT_DIR%\logs"

if not exist "%LOG_DIR%" mkdir "%LOG_DIR%" >nul 2>&1
for /f %%I in ('powershell -NoProfile -Command "Get-Date -Format yyyy-MM-dd_HH-mm-ss"') do set "TS=%%I"
set "LOG_FILE=%LOG_DIR%\github_release_%TS%.log"
set "LAST_LOG=%LOG_DIR%\last_github_release.log"

call :log "============================================================================"
call :log " AnimationMotionRevolution - GitHub Repository Update & Release"
call :log "============================================================================"
call :log " Project Dir: %PROJECT_DIR%"
call :log " Branch:      %BRANCH%"
call :log ""

:: ----------------------------------------------------------------------------
:: [1/6] Locate git and GitHub CLI (gh)
:: ----------------------------------------------------------------------------
call :log "[1/6] Checking git and GitHub CLI (gh)..."

set "GIT_EXE="
for /f "delims=" %%G in ('where git 2^>nul') do if not defined GIT_EXE set "GIT_EXE=%%G"
if not defined GIT_EXE if exist "C:\Program Files\Git\cmd\git.exe" set "GIT_EXE=C:\Program Files\Git\cmd\git.exe"
if not defined GIT_EXE (
    call :fail "1_tools" "git.exe wurde nicht gefunden. Bitte Git for Windows installieren."
    goto :done_fail
)

set "GH_EXE="
for /f "delims=" %%H in ('where gh 2^>nul') do if not defined GH_EXE set "GH_EXE=%%H"
if not defined GH_EXE if exist "C:\Program Files\GitHub CLI\gh.exe" set "GH_EXE=C:\Program Files\GitHub CLI\gh.exe"
if not defined GH_EXE if exist "%LOCALAPPDATA%\Programs\GitHub CLI\gh.exe" set "GH_EXE=%LOCALAPPDATA%\Programs\GitHub CLI\gh.exe"

call :log "      git: %GIT_EXE%"
if defined GH_EXE (
    call :log "      gh:  %GH_EXE%"
) else (
    call :log "      gh:  nicht gefunden (nur Git-Push moeglich, kein automatischer Release-Upload)"
)

:: ----------------------------------------------------------------------------
:: [2/6] Read project name and version from CMakeLists.txt
:: ----------------------------------------------------------------------------
call :log "[2/6] Reading project metadata from CMakeLists.txt..."
if not exist "%PROJECT_DIR%\CMakeLists.txt" (
    call :fail "2_version" "CMakeLists.txt wurde im Projektordner nicht gefunden."
    goto :done_fail
)

set "PROJ_NAME="
set "VERSION="
for /f "usebackq tokens=1,2 delims=|" %%A in (`powershell -NoProfile -Command "$c = Get-Content -Raw 'CMakeLists.txt'; if ($c -match '(?s)project\s*\(\s*([A-Za-z0-9_-]+).*?VERSION\s+([0-9]+\.[0-9]+(?:\.[0-9]+){0,2})') { Write-Output ($Matches[1] + '|' + $Matches[2]) }"`) do (
    set "PROJ_NAME=%%A"
    set "VERSION=%%B"
)
if not defined PROJ_NAME set "PROJ_NAME=AnimationMotionRevolution"
if not defined VERSION (
    call :fail "2_version" "Konnte VERSION in CMakeLists.txt nicht automatisch auslesen."
    goto :done_fail
)
set "TAG=v%VERSION%"
call :log "      Project: %PROJ_NAME% | Version: %VERSION% (Tag: %TAG%)"

:: ----------------------------------------------------------------------------
:: [3/6] Ensure clean .gitignore and valid git repository / remote
:: ----------------------------------------------------------------------------
call :log "[3/6] Verifying .gitignore and git remote..."

if not exist "%PROJECT_DIR%\.gitignore" (
    (
        echo # Build ^& Toolchain outputs
        echo build/
        echo out/
        echo dist/
        echo logs/
        echo extern/
        echo vcpkg_installed/
        echo .vs/
        echo .cache/
        echo CMakeUserPresets.json
        echo.
        echo # Crash / Build logs ^& temporary archives
        echo *.log
        echo *.zip
        echo *.7z
        echo *.pdb
        echo *.dll
        echo *.exe
        echo *.obj
        echo *.pch
        echo *.idb
        echo *.tlog
    ) > "%PROJECT_DIR%\.gitignore"
    call :log "      Created default .gitignore."
)

if not exist "%PROJECT_DIR%\.git" (
    call :log "      Initializing new git repository on branch %BRANCH%..."
    "%GIT_EXE%" init -b "%BRANCH%" >> "%LOG_FILE%" 2>&1
    if errorlevel 1 (
        call :fail "3_git_init" "git init fehlgeschlagen."
        goto :done_fail
    )
)

set "CURR_ORIGIN="
for /f "delims=" %%R in ('"%GIT_EXE%" remote get-url origin 2^>nul') do set "CURR_ORIGIN=%%R"

set "REPO_SLUG=%DEFAULT_REPO_SLUG%"
if defined CURR_ORIGIN (
    for /f "usebackq delims=" %%S in (`powershell -NoProfile -Command "'!CURR_ORIGIN!' -replace '\.git$','' -replace '^https?://[^/]+/','' -replace '^git@[^:]+:',''"`) do (
        if not "%%~S"=="" set "REPO_SLUG=%%~S"
    )
    set "REPO_URL=!CURR_ORIGIN!"
    call :log "      Remote origin OK: !CURR_ORIGIN! (Slug: !REPO_SLUG!)"
) else (
    set "REPO_URL=https://github.com/%REPO_SLUG%.git"
    "%GIT_EXE%" remote add origin "%REPO_URL%" >> "%LOG_FILE%" 2>&1
    if errorlevel 1 (
        call :fail "3_git_remote" "git remote add origin fehlgeschlagen."
        goto :done_fail
    )
    call :log "      Added remote origin: %REPO_URL%"
)

set "CURR_BRANCH="
for /f "delims=" %%B in ('"%GIT_EXE%" rev-parse --abbrev-ref HEAD 2^>nul') do set "CURR_BRANCH=%%B"
if defined CURR_BRANCH (
    if /i not "%CURR_BRANCH%"=="%BRANCH%" (
        if /i not "%CURR_BRANCH%"=="HEAD" (
            call :log "      Renaming branch from %CURR_BRANCH% to %BRANCH%..."
            "%GIT_EXE%" branch -M "%BRANCH%" >> "%LOG_FILE%" 2>&1
        )
    )
)

:: ----------------------------------------------------------------------------
:: [4/6] Stage, review, commit and push changes to GitHub
:: ----------------------------------------------------------------------------
call :log "[4/6] Checking repository status..."
"%GIT_EXE%" add -A >> "%LOG_FILE%" 2>&1
if errorlevel 1 (
    call :fail "4_git_add" "git add -A fehlgeschlagen."
    goto :done_fail
)

echo.
echo --- Geaenderte / neue Dateien (git status -s) ---
"%GIT_EXE%" status -s
echo -------------------------------------------------
echo.

"%GIT_EXE%" diff --cached --quiet
if errorlevel 1 (
    set "DEFAULT_MSG=Release %TAG% - Stability, Physics & Cache Optimizations"
    echo Standard Commit-Nachricht: !DEFAULT_MSG!
    set "USER_MSG="
    set /p "USER_MSG=Eigene Commit-Nachricht eingeben (oder ENTER fuer Standard): "
    if "!USER_MSG!"=="" (
        set "COMMIT_MSG=!DEFAULT_MSG!"
    ) else (
        set "COMMIT_MSG=!USER_MSG!"
    )
    call :log "      Committing: !COMMIT_MSG!"
    "%GIT_EXE%" commit -m "!COMMIT_MSG!" >> "%LOG_FILE%" 2>&1
    if errorlevel 1 (
        call :fail "4_git_commit" "git commit fehlgeschlagen. Pruefe user.name / user.email in git config."
        goto :done_fail
    )
) else (
    call :log "      Keine neuen Datei-Aenderungen zum Committen (Working Tree sauber)."
)

"%GIT_EXE%" rev-parse --verify HEAD >nul 2>&1
if errorlevel 1 (
    call :fail "4_git_head" "Kein Commit (HEAD) vorhanden. Bitte mindestens eine Datei im Projekt ablegen."
    goto :done_fail
)

call :log "      Pushing branch %BRANCH% to origin..."
"%GIT_EXE%" push -u origin "%BRANCH%" >> "%LOG_FILE%" 2>&1
if errorlevel 1 (
    call :log "      Direkter Push abgelehnt - versuche git pull --rebase origin %BRANCH%..."
    "%GIT_EXE%" pull --rebase origin "%BRANCH%" >> "%LOG_FILE%" 2>&1
    if errorlevel 1 (
        call :fail "4_git_push" "git pull --rebase fehlgeschlagen (Konflikt oder fehlende Berechtigung)."
        goto :done_fail
    )
    "%GIT_EXE%" push -u origin "%BRANCH%" >> "%LOG_FILE%" 2>&1
    if errorlevel 1 (
        call :fail "4_git_push" "git push nach Rebase fehlgeschlagen."
        goto :done_fail
    )
)
call :log "      Branch %BRANCH% erfolgreich auf GitHub aktualisiert."

:: ----------------------------------------------------------------------------
:: [5/6] Optional: Create or update GitHub Release & package/upload ZIP asset
:: ----------------------------------------------------------------------------
echo.
set "DO_RELEASE=J"
set /p "DO_RELEASE=GitHub Release %TAG% erstellen/aktualisieren und ZIP hochladen? [J/n]: "
if /i "%DO_RELEASE%"=="n" goto :done_ok
if /i "%DO_RELEASE%"=="nein" goto :done_ok

if not defined GH_EXE (
    call :fail "5_gh_missing" "GitHub CLI (gh.exe) ist nicht installiert. Code wurde gepusht, aber Release konnte nicht erstellt werden."
    goto :done_fail
)

call :log "[5/6] Checking GitHub CLI authentication..."
"%GH_EXE%" auth status >> "%LOG_FILE%" 2>&1
if errorlevel 1 (
    call :fail "5_gh_auth" "GitHub CLI ist nicht angemeldet. Bitte einmalig 'gh auth login' ausfuehren."
    goto :done_fail
)

set "FOUND_BUILD_DIR="
for %%D in (
    "%PROJECT_DIR%\out\release"
    "%PROJECT_DIR%\build\relwithdebinfo"
    "%PROJECT_DIR%\build\release"
) do (
    if not defined FOUND_BUILD_DIR if exist "%%~D\%PROJ_NAME%.dll" set "FOUND_BUILD_DIR=%%~D"
)

set "ASSET_ZIP="
if exist "%DIST_DIR%" (
    for /f "delims=" %%Z in ('dir /b /a-d /o-d "%DIST_DIR%\*%PROJ_NAME%*%VERSION%*.zip" 2^>nul') do (
        if not defined ASSET_ZIP set "ASSET_ZIP=%DIST_DIR%\%%Z"
    )
    if not defined ASSET_ZIP (
        for /f "delims=" %%Z in ('dir /b /a-d /o-d "%DIST_DIR%\*.zip" 2^>nul') do (
            if not defined ASSET_ZIP set "ASSET_ZIP=%DIST_DIR%\%%Z"
        )
    )
)

if not defined ASSET_ZIP if defined FOUND_BUILD_DIR (
    call :log "      Kein ZIP in dist\ gefunden - erstelle Release-Paket aus !FOUND_BUILD_DIR!..."
    if not exist "%DIST_DIR%" mkdir "%DIST_DIR%" >nul 2>&1
    set "AUTO_STAGE=%DIST_DIR%\_stage_%TAG%"
    if exist "!AUTO_STAGE!" rmdir /s /q "!AUTO_STAGE!"
    mkdir "!AUTO_STAGE!\SKSE\Plugins" >nul 2>&1
    copy /y "!FOUND_BUILD_DIR!\%PROJ_NAME%.dll" "!AUTO_STAGE!\SKSE\Plugins\" >nul
    if exist "!FOUND_BUILD_DIR!\%PROJ_NAME%.pdb" copy /y "!FOUND_BUILD_DIR!\%PROJ_NAME%.pdb" "!AUTO_STAGE!\SKSE\Plugins\" >nul
    if exist "!FOUND_BUILD_DIR!\%PROJ_NAME%.ini" (
        copy /y "!FOUND_BUILD_DIR!\%PROJ_NAME%.ini" "!AUTO_STAGE!\SKSE\Plugins\" >nul
    ) else if exist "%PROJECT_DIR%\config\%PROJ_NAME%.ini" (
        copy /y "%PROJECT_DIR%\config\%PROJ_NAME%.ini" "!AUTO_STAGE!\SKSE\Plugins\" >nul
    ) else if exist "%PROJECT_DIR%\%PROJ_NAME%.ini" (
        copy /y "%PROJECT_DIR%\%PROJ_NAME%.ini" "!AUTO_STAGE!\SKSE\Plugins\" >nul
    )
    set "ASSET_ZIP=%DIST_DIR%\%PROJ_NAME%-%TAG%.zip"
    if exist "!ASSET_ZIP!" del /f /q "!ASSET_ZIP!"
    powershell -NoProfile -Command "Compress-Archive -Path '!AUTO_STAGE!\*' -DestinationPath '!ASSET_ZIP!' -Force" >> "%LOG_FILE%" 2>&1
    rmdir /s /q "!AUTO_STAGE!" >nul 2>&1
    if not exist "!ASSET_ZIP!" set "ASSET_ZIP="
)

if defined ASSET_ZIP (
    call :log "      Release Asset: !ASSET_ZIP!"
) else (
    call :log "      WARNUNG: Kein Release-ZIP oder Build-DLL gefunden (erstelle Release ohne ZIP-Asset)."
)

:: ----------------------------------------------------------------------------
:: [6/6] Sync tag and create/update GitHub Release
:: ----------------------------------------------------------------------------
call :log "[6/6] Syncing tag %TAG% and publishing GitHub Release..."
"%GIT_EXE%" tag -f -a "%TAG%" -m "%PROJ_NAME% %TAG%" >> "%LOG_FILE%" 2>&1
if errorlevel 1 (
    call :fail "6_git_tag" "Erstellen von Tag %TAG% fehlgeschlagen."
    goto :done_fail
)
"%GIT_EXE%" push -f origin "%TAG%" >> "%LOG_FILE%" 2>&1
if errorlevel 1 (
    call :fail "6_git_push_tag" "Push von Tag %TAG% fehlgeschlagen."
    goto :done_fail
)

"%GH_EXE%" release view "%TAG%" --repo "%REPO_SLUG%" >nul 2>&1
if errorlevel 1 (
    call :log "      Creating new GitHub Release %TAG%..."
    if defined ASSET_ZIP (
        "%GH_EXE%" release create "%TAG%" "!ASSET_ZIP!" --repo "%REPO_SLUG%" --title "%PROJ_NAME% %TAG%" --generate-notes >> "%LOG_FILE%" 2>&1
    ) else (
        "%GH_EXE%" release create "%TAG%" --repo "%REPO_SLUG%" --title "%PROJ_NAME% %TAG%" --generate-notes >> "%LOG_FILE%" 2>&1
    )
    if errorlevel 1 (
        call :fail "6_gh_create" "gh release create fuer %TAG% fehlgeschlagen."
        goto :done_fail
    )
) else (
    call :log "      Updating existing GitHub Release %TAG%..."
    "%GH_EXE%" release edit "%TAG%" --repo "%REPO_SLUG%" --title "%PROJ_NAME% %TAG%" >> "%LOG_FILE%" 2>&1
    if defined ASSET_ZIP (
        "%GH_EXE%" release upload "%TAG%" "!ASSET_ZIP!" --repo "%REPO_SLUG%" --clobber >> "%LOG_FILE%" 2>&1
        if errorlevel 1 (
            call :fail "6_gh_upload" "gh release upload (--clobber) fuer %TAG% fehlgeschlagen."
            goto :done_fail
        )
    )
)

:done_ok
call :log ""
call :log "============================================================================"
call :log " FERTIG - Repo & Release erfolgreich aktualisiert (%TAG%)"
call :log " URL: https://github.com/%REPO_SLUG%"
call :log "============================================================================"
copy /y "%LOG_FILE%" "%LAST_LOG%" >nul 2>&1
echo.
pause
exit /b 0

:done_fail
copy /y "%LOG_FILE%" "%LAST_LOG%" >nul 2>&1
echo.
echo [ERROR] Siehe Log-Datei: %LOG_FILE%
echo.
pause
exit /b 1

:log
set "LOG_LINE=%~1"
if not defined LOG_LINE (
    echo.
    echo.>> "%LOG_FILE%"
) else (
    echo(!LOG_LINE!
    echo(!LOG_LINE!>> "%LOG_FILE%"
)
exit /b 0

:fail
call :log ""
call :log "============================================================================"
call :log " FEHLER bei Schritt: %~1"
call :log " Grund: %~2"
call :log "============================================================================"
exit /b 1
