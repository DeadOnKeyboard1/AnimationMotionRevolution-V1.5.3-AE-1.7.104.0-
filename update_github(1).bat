@echo off
setlocal EnableExtensions DisableDelayedExpansion
chcp 65001 >nul 2>&1
set "AMR_UPDATE_SCRIPT=%~f0"
powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -Command "$ErrorActionPreference='Stop'; $s=[IO.File]::ReadAllText($env:AMR_UPDATE_SCRIPT); $p=[regex]::Split($s,'(?m)^# POWERSHELL_PAYLOAD\r?$'); if($p.Count -ne 2){throw 'Embedded script missing'}; & ([scriptblock]::Create($p[1]))"
set "RC=%ERRORLEVEL%"
echo.
if not "%RC%"=="0" echo Update failed. See logs\last_github_release.log.
if /i not "%~1"=="/nopause" pause
exit /b %RC%
# POWERSHELL_PAYLOAD
$ErrorActionPreference = 'Stop'
$Repo = 'DeadOnKeyboard1/AnimationMotionRevolution-V1.5.3-AE-1.7.104.0-'
$RepoUrl = "https://github.com/$Repo.git"
$Branch = 'main'
$Root = Split-Path -Parent $env:AMR_UPDATE_SCRIPT
Set-Location -LiteralPath $Root
$LogDir = Join-Path $Root 'logs'
New-Item -ItemType Directory -Force -Path $LogDir | Out-Null
$Log = Join-Path $LogDir ('github_release_' + (Get-Date -Format 'yyyy-MM-dd_HH-mm-ss_fff') + '.log')
$LastLog = Join-Path $LogDir 'last_github_release.log'
$Step = 'initialization'
$ExitCode = 1

function Say([string]$Message) {
    Write-Host $Message
    Add-Content -LiteralPath $Log -Value $Message -Encoding UTF8
}
function Run([string]$Exe, [string[]]$Arguments, [switch]$AllowFailure, [switch]$Quiet) {
    # Windows PowerShell 5.1 can turn native stderr into ErrorRecords.
    # Native exit codes, not stderr text, determine success.
    $ErrorActionPreference = 'Continue'
    $output = @(& $Exe @Arguments 2>&1)
    $code = $LASTEXITCODE
    foreach ($line in $output) {
        $str = [string]$line
        if ($Quiet) { Add-Content -LiteralPath $Log -Value $str -Encoding UTF8 }
        else { Say $str }
    }
    if ($code -ne 0 -and -not $AllowFailure) {
        throw "Command failed (exit $code): $([IO.Path]::GetFileName($Exe)) $($Arguments -join ' ')"
    }
    return [pscustomobject]@{ Code = $code; Lines = @($output | ForEach-Object { [string]$_ }) }
}
function Git([string[]]$Arguments, [switch]$AllowFailure, [switch]$Quiet) {
    Run -Exe $GitExe -Arguments $Arguments -AllowFailure:$AllowFailure -Quiet:$Quiet
}
function Gh([string[]]$Arguments, [switch]$AllowFailure, [switch]$Quiet) {
    Run -Exe $GhExe -Arguments $Arguments -AllowFailure:$AllowFailure -Quiet:$Quiet
}
function Find-Exe([string]$Name, [string[]]$Fallbacks) {
    $cmd = Get-Command $Name -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($cmd) { return $cmd.Source }
    foreach ($p in $Fallbacks) { if ($p -and (Test-Path -LiteralPath $p -PathType Leaf)) { return $p } }
    return $null
}
function Confirm-Yes([string]$Prompt) {
    return ((Read-Host "$Prompt [j/N]") -match '^(j|ja|y|yes)$')
}
function Get-Commit([string]$Ref) {
    $result = Git @('rev-parse','--verify',$Ref) -AllowFailure -Quiet
    if ($result.Code -eq 0) { return ($result.Lines | Select-Object -Last 1).Trim() }
    return $null
}
function Assert-RepoCleanState {
    foreach ($item in @('MERGE_HEAD','CHERRY_PICK_HEAD','REVERT_HEAD','rebase-merge','rebase-apply','sequencer')) {
        $p = (Git @('rev-parse','--git-path',$item) -Quiet).Lines[-1]
        if (Test-Path -LiteralPath $p) { throw "Git operation already in progress ($item). Finish or abort it manually before running this script." }
    }
}
function Find-ReleaseZip {
    $dist = Join-Path $Root 'dist'
    $versionPattern = '(?<![0-9.])' + [regex]::Escape($Version) + '(?![0-9.]|[A-Za-z])'
    if (Test-Path -LiteralPath $dist) {
        $zip = Get-ChildItem -LiteralPath $dist -Filter '*.zip' -File | Where-Object {
            $_.Name -like "*$Project*" -and $_.BaseName -match $versionPattern -and $_.BaseName -notmatch '(?i)(source|symbols-only)'
        } | Sort-Object LastWriteTime -Descending | Select-Object -First 1
        if ($zip) { return $zip.FullName }
    }
    $build = @('out\release','build\relwithdebinfo','build\release') | ForEach-Object { Join-Path $Root $_ } | Where-Object {
        Test-Path -LiteralPath (Join-Path $_ "$Project.dll") -PathType Leaf
    } | Select-Object -First 1
    if (-not $build) { throw "No ZIP for $Version and no build DLL found. Build/package the current version first." }
    if (-not (Confirm-Yes "Kein passendes ZIP. Vorhandene DLL aus $build als Version $Version packen?")) { throw 'Packaging cancelled. Build/version must be verified by the user.' }
    New-Item -ItemType Directory -Force -Path $dist | Out-Null
    $stage = Join-Path ([IO.Path]::GetTempPath()) ('AMR_release_' + [guid]::NewGuid().ToString('N'))
    $plugins = Join-Path $stage 'SKSE\Plugins'
    New-Item -ItemType Directory -Force -Path $plugins | Out-Null
    try {
        Copy-Item -LiteralPath (Join-Path $build "$Project.dll") -Destination $plugins
        $pdb = Join-Path $build "$Project.pdb"
        if (Test-Path -LiteralPath $pdb) { Copy-Item -LiteralPath $pdb -Destination $plugins }
        foreach ($ini in @((Join-Path $build "$Project.ini"),(Join-Path $Root "config\$Project.ini"),(Join-Path $Root "$Project.ini"))) {
            if (Test-Path -LiteralPath $ini) { Copy-Item -LiteralPath $ini -Destination $plugins; break }
        }
        foreach ($file in @('LICENSE','LICENSES','NOTICE.md','README.md','RELEASE-NOTES.md')) {
            $p = Join-Path $Root $file
            if (Test-Path -LiteralPath $p) { Copy-Item -LiteralPath $p -Destination $stage -Recurse }
        }
        $asset = Join-Path $dist "$Project-$Tag.zip"
        Compress-Archive -Path (Join-Path $stage '*') -DestinationPath $asset -Force
        return $asset
    } finally { Remove-Item -LiteralPath $stage -Recurse -Force -ErrorAction SilentlyContinue }
}

try {
    Say '======================================================================'
    Say ' AnimationMotionRevolution - GitHub Update & Release (fixed v2)'
    Say " Project: $Root"
    Say " Target:  https://github.com/$Repo"
    Say " Branch:  $Branch"
    Say '======================================================================'
    $Step = '1_tools'
    Say '[1/6] Checking Git and GitHub CLI...'
    $GitExe = Find-Exe 'git.exe' @('C:\Program Files\Git\cmd\git.exe','C:\Program Files\Git\bin\git.exe')
    $GhExe = Find-Exe 'gh.exe' @('C:\Program Files\GitHub CLI\gh.exe',"$env:LOCALAPPDATA\Programs\GitHub CLI\gh.exe")
    if (-not $GitExe) { throw 'Git for Windows not found.' }
    Say " git: $GitExe"
    if ($GhExe) { Say " gh:  $GhExe" } else { Say ' gh not found; Git-only update is possible with configured Git credentials.' }

    $Step = '2_version'
    Say '[2/6] Reading CMake project/version...'
    $cmake = Get-Content -LiteralPath (Join-Path $Root 'CMakeLists.txt') -Raw
    if ($cmake -notmatch '(?is)\bproject\s*\(\s*([A-Za-z0-9_-]+)[^)]*?\bVERSION\s+([0-9]+\.[0-9]+(?:\.[0-9]+){0,2})\b') { throw 'CMake project name/version not found.' }
    $Project = $Matches[1]; $Version = $Matches[2]; $Tag = "v$Version"
    if ($Project -ne 'AnimationMotionRevolution') { throw "Unexpected project: $Project" }
    Say " $Project $Version ($Tag)"

    $Step = '3_git_remote'
    Say '[3/6] Repairing Git repository and origin...'
    if (-not (Test-Path -LiteralPath (Join-Path $Root '.git'))) {
        Git @('init','-b',$Branch) | Out-Null
    }
    $prefix = Git @('rev-parse','--show-prefix') -Quiet
    if (($prefix.Lines -join '').Trim()) { throw 'Script is not in the root of its Git repository.' }
    Assert-RepoCleanState
    $currentBranch = (Git @('symbolic-ref','--short','HEAD') -Quiet).Lines[-1].Trim()
    if ($currentBranch -ne $Branch) {
        if (Get-Commit "refs/heads/$Branch") { throw "Local branch $Branch already exists. Switch to it manually first." }
        Git @('branch','-m',$Branch) | Out-Null
    }
    # Repair even incomplete origin entries or multiple old URLs.
    Git @('config','--local','--replace-all','remote.origin.url',$RepoUrl) | Out-Null
    Git @('config','--local','--replace-all','remote.origin.fetch','+refs/heads/*:refs/remotes/origin/*') | Out-Null
    # A previous separate push URL must not redirect a push elsewhere.
    Git @('config','--local','--replace-all','remote.origin.pushurl',$RepoUrl) | Out-Null
    $fetchUrls = (Git @('remote','get-url','--all','origin') -Quiet).Lines
    $pushUrls = (Git @('remote','get-url','--push','--all','origin') -Quiet).Lines
    if ($fetchUrls.Count -ne 1 -or $pushUrls.Count -ne 1 -or $fetchUrls[0].Trim() -ne $RepoUrl -or $pushUrls[0].Trim() -ne $RepoUrl) { throw 'Unexpected effective origin URL(s). Check Git URL rewriting or multiple remotes.' }
    Say " origin: $RepoUrl"
    if ($GhExe) {
        $auth = Gh @('auth','status','--hostname','github.com') -AllowFailure
        if ($auth.Code -eq 0) { Gh @('auth','setup-git','--hostname','github.com') | Out-Null }
        else { Say ' GitHub CLI is not authenticated. Git will use existing credentials; release requires gh auth login.' }
    }
    Git @('fetch','--no-tags','origin',"+refs/heads/${Branch}:refs/remotes/origin/$Branch") | Out-Null
    $RemoteRef = "refs/remotes/origin/$Branch"
    if (-not (Get-Commit $RemoteRef)) { throw 'Remote branch not found after fetch.' }

    $Step = '4_git_commit_push'
    Say '[4/6] Staging, committing and synchronizing source...'
    $ignore = Join-Path $Root '.gitignore'
    if (-not (Test-Path -LiteralPath $ignore)) {
        @('build/','out/','dist/','logs/','extern/','vcpkg_installed/','.vs/','.cache/','CMakeUserPresets.json','*.log','*.zip','*.7z','*.pdb','*.dll','*.exe','*.obj','*.pch','*.idb','*.tlog') | Set-Content -LiteralPath $ignore -Encoding ASCII
    }
    # Git add with explicit exclude pathspecs can report ignored directories
    # as errors. Use the root ignore rules and stage without pathspecs.
    foreach ($dir in @('dist','logs')) {
        $ignored = Git @('check-ignore','--no-index','--',"$dir/") -AllowFailure -Quiet
        if ($ignored.Code -eq 1) {
            [IO.File]::AppendAllText($ignore, "`r`n/$dir/`r`n", (New-Object System.Text.UTF8Encoding($false)))
        } elseif ($ignored.Code -ne 0) { throw "Could not check ignore rule for $dir/." }
        $verified = Git @('check-ignore','--no-index','--',"$dir/") -AllowFailure -Quiet
        if ($verified.Code -ne 0) { throw "Could not verify ignore rule for $dir/." }
    }
    # Ignore rules do not apply to files that are already tracked or staged.
    # Stop instead of publishing artifacts or silently deleting tracked files.
    $trackedArtifacts = Git @('ls-files','--','dist','logs') -Quiet
    if (@($trackedArtifacts.Lines | Where-Object { $_.Trim() }).Count -gt 0) {
        Say ' dist/ or logs/ contains already tracked/staged files:'
        foreach ($file in $trackedArtifacts.Lines) { Say "  $file" }
        throw 'Remove these artifacts from the Git index only (git rm -r --cached --ignore-unmatch -- dist logs), then rerun. Local files are preserved by that command.'
    }
    Git @('add','-A') | Out-Null
    Say ' Staged changes:'
    Git @('status','--short','--untracked-files=no') | Out-Null
    $diff = Git @('diff','--cached','--quiet') -AllowFailure -Quiet
    if ($diff.Code -eq 1) {
        $defaultMessage = "Release $Tag - Stability, Physics & Cache Optimizations"
        $message = Read-Host "Commit-Nachricht [ENTER = $defaultMessage]"
        if ([string]::IsNullOrWhiteSpace($message)) { $message = $defaultMessage }
        Git @('commit','-m',$message) | Out-Null
    } elseif ($diff.Code -ne 0) { throw 'Could not check staged changes.' }
    $head = Get-Commit 'HEAD'
    if (-not $head) { throw 'No valid local HEAD commit.' }
    $remoteHead = Get-Commit $RemoteRef
    $isAncestor = Git @('merge-base','--is-ancestor',$remoteHead,$head) -AllowFailure -Quiet
    if ($isAncestor.Code -eq 1) {
        $common = Git @('merge-base',$head,$remoteHead) -AllowFailure -Quiet
        if ($common.Code -eq 1) {
            Say ' Local and remote repositories have unrelated histories.'
            Say ' The local project snapshot can become the new state while keeping ALL old GitHub commits.'
            Say ' Files present ONLY on GitHub will be removed from the new branch tip (but remain in old commits).'
            Git @('diff','--stat',$remoteHead,$head) | Out-Null
            Git @('diff','--name-status','--diff-filter=D',$remoteHead,$head) | Out-Null
            if (-not (Confirm-Yes 'Lokalen Stand komplett uebernehmen und alte GitHub-Historie erhalten?')) { throw 'Unrelated history integration cancelled. No remote push performed.' }
            Git @('merge','--allow-unrelated-histories','--no-ff','-s','ours','-m',"Integrate existing GitHub history for $Tag",$remoteHead) | Out-Null
        } elseif ($common.Code -eq 0) {
            Say ' Remote has commits missing locally. A merge could change the source behind your built ZIP.'
            Say " Review origin/$Branch and merge/rebase manually, rebuild if needed, then rerun."
            throw 'Remote branch is ahead or divergent. No remote push performed.'
        } else { throw 'Could not compare local and remote histories.' }
    } elseif ($isAncestor.Code -ne 0) { throw 'Could not verify branch ancestry.' }
    Git @('push','--no-follow-tags','-u','origin',"refs/heads/${Branch}:refs/heads/$Branch") | Out-Null
    $head = Get-Commit 'HEAD'
    Say " Source pushed successfully: $head"

    $Step = '5_release_asset'
    Say '[5/6] Preparing release...'
    $answer = Read-Host "GitHub Release $Tag erstellen/aktualisieren und ZIP hochladen? [J/n]"
    if ($answer -notmatch '^(|j|ja|y|yes|n|nein|no)$') { throw 'Invalid release selection. Rerun and enter J or N.' }
    if ($answer -match '^(n|nein|no)$') {
        Say ' Source update complete. Release skipped by user.'
    } else {
        if (-not $GhExe) { throw 'Source pushed, but GitHub CLI (gh.exe) is missing.' }
        Gh @('auth','status','--hostname','github.com') | Out-Null
        $asset = Find-ReleaseZip
        if (-not (Test-Path -LiteralPath $asset -PathType Leaf)) { throw 'Release ZIP not found.' }
        Say " Release asset: $asset"
        $Step = '6_tag_release'
        Say '[6/6] Synchronizing tag and publishing release...'
        $tagRef = "refs/tags/$Tag"
        $remoteTags = Git @('ls-remote','--tags','origin',$tagRef,"${tagRef}^{}") -Quiet
        $tagObject = $null; $tagCommit = $null
        foreach ($line in $remoteTags.Lines) {
            $parts = $line -split '\s+',2
            if ($parts.Count -eq 2) {
                if ($parts[1] -eq $tagRef) { $tagObject = $parts[0] }
                if ($parts[1] -eq "${tagRef}^{}") { $tagCommit = $parts[0] }
            }
        }
        if ($tagObject -and -not $tagCommit) { $tagCommit = $tagObject }
        if ($tagObject -and $tagCommit -eq $head) {
            Say ' Remote tag already points to current commit.'
            Git @('fetch','--no-tags','origin',"+${tagRef}:$tagRef") | Out-Null
        } else {
            if ($tagObject) {
                Say " Existing published tag points to $tagCommit, new commit is $head."
                if (-not (Confirm-Yes "Veroeffentlichten Tag $Tag bewusst auf neuen Commit verschieben?")) { throw 'Tag update cancelled. Use a new version or explicitly approve moving the published tag.' }
            }
            $localTagCommit = Get-Commit "${tagRef}^{commit}"
            if ($localTagCommit -ne $head) {
                Git @('tag','-f','-a',$Tag,'-m',"$Project $Tag",$head) | Out-Null
            }
            if ($tagObject) {
                Git @('push','--no-follow-tags',"--force-with-lease=${tagRef}:$tagObject",'origin',"${tagRef}:$tagRef") | Out-Null
            } else { Git @('push','--no-follow-tags','origin',"${tagRef}:$tagRef") | Out-Null }
        }
        $release = Gh @('release','view',$Tag,'--repo',$Repo,'--json','tagName') -AllowFailure -Quiet
        if ($release.Code -eq 0) {
            Gh @('release','edit',$Tag,'--repo',$Repo,'--title',"$Project $Tag") | Out-Null
            Gh @('release','upload',$Tag,$asset,'--repo',$Repo,'--clobber') | Out-Null
        } else {
            Gh @('release','create',$Tag,$asset,'--repo',$Repo,'--verify-tag','--title',"$Project $Tag",'--generate-notes') | Out-Null
        }
        Say " Release published: https://github.com/$Repo/releases/tag/$Tag"
    }
    Say '======================================================================'
    Say ' SUCCESS - requested operations completed.'
    Say " https://github.com/$Repo"
    Say '======================================================================'
    $ExitCode = 0
} catch {
    Say '======================================================================'
    Say " ERROR in step: $Step"
    Say " Reason: $($_.Exception.Message)"
    Say " Log: $Log"
    Say '======================================================================'
} finally {
    if (Test-Path -LiteralPath $Log) { Copy-Item -LiteralPath $Log -Destination $LastLog -Force }
}
exit $ExitCode
