# Builds T7Patch.dll with MinGW-w64 GCC, plus the
# T7PatchSettings.exe settings window (C++/Win32), and gathers the result into
# dist\ ready to hand out.
#
# Requirements: a 64-bit MinGW-w64 GCC (e.g. TDM-GCC, MSYS2
# mingw-w64-x86_64-gcc or WinLibs) with g++ and windres on PATH. Without windres
# the build still works, just without the icon and file version info.
#
#   .\build.ps1                 -> dist\T7Patch.dll, dist\T7PatchSettings.exe,
#                                  dist\README.txt, dist\LICENSE-MinHook.txt
#   .\build.ps1 -Zip            -> also dist\T7Patch-<version>.zip
#   .\build.ps1 -NoGui          -> skip the settings window
#   .\build.ps1 -Test           -> also run the checks in tests\ first
#   .\build.ps1 -Load          -> bump the version, build, commit, push and
#                                  publish a GitHub release of the result
#   .\build.ps1 -Output C:\x.dll  (custom paths skip the dist packaging)
#
# Intermediate files (version header, compiled resources) go to build\.

param(
    [string]$Output = "dist\T7Patch.dll",
    [string]$GuiOutput = "dist\T7PatchSettings.exe",
    [switch]$NoGui,
    [switch]$Test,
    [switch]$Zip,
    [switch]$Load
)

$ErrorActionPreference = "Stop"
Set-Location $PSScriptRoot

foreach ($tool in "gcc", "g++") {
    if (-not (Get-Command $tool -ErrorAction SilentlyContinue)) {
        throw "'$tool' was not found on PATH."
    }
}

# --- -Test: the checks that need no game ---------------------------------------
# The headers under test are deliberately free of the game - StatsPathCheck.h
# needs only the baked schema, ReliableAckFix.h's ack_in_window is pure
# arithmetic - so they compile and run right here. Every tests\*_test.cpp is a
# self-contained program with its own main; each is built and run in turn.
#
# Before the binaries, not after: a broken check is worth knowing about in
# seconds rather than at the end of a full build, and a failure throws, so there
# is no way to build past it and ship the result.
# A release is only as good as its checks, and they take seconds.
if ($Load) { $Test = $true }
if ($Test) {
    New-Item -ItemType Directory -Force "build" | Out-Null
    $testSources = Get-ChildItem "tests\*_test.cpp" | Sort-Object Name
    if (-not $testSources) { throw "-Test: no tests\*_test.cpp found." }
    foreach ($testSource in $testSources) {
        $testExe = "build\$($testSource.BaseName).exe"
        & g++ "-std=c++20" "-O2" "-Wall" "-Isrc" $testSource.FullName "-o" $testExe
        if ($LASTEXITCODE -ne 0) { throw "g++ (tests) failed on $($testSource.Name) ($LASTEXITCODE)" }
        & ".\$testExe"
        if ($LASTEXITCODE -ne 0) { throw "tests failed ($($testSource.Name)) - nothing was built." }
    }
}

# --- -Load: bump the version, then publish a release at the end ----------------
# The bump happens before the version is read below, so everything this build
# produces already carries the new number. Publishing waits until after the
# build, so a broken build never leaves a committed bump behind.
if ($Load) {
    if ($NoGui) { throw "-Load builds a release, so it cannot be used with -NoGui." }
    if (-not (Get-Command git -ErrorAction SilentlyContinue)) {
        throw "-Load needs 'git' on PATH."
    }
    if (-not (Get-Command gh -ErrorAction SilentlyContinue)) {
        throw "-Load needs the GitHub CLI ('gh') on PATH."
    }
    $null = & gh auth token
    if ($LASTEXITCODE -ne 0) { throw "-Load needs 'gh auth login' first." }

    $dirty = & git status --porcelain
    if ($LASTEXITCODE -ne 0) { throw "-Load needs this to be a git repository." }
    if ($dirty) {
        throw ("-Load needs a clean working tree: a release has to point at a commit, " +
               "and anything uncommitted would not be in it. Commit or stash first.")
    }

    $header = Get-Content "src\framework.h" -Raw
    if ($header -notmatch 'ZBR_VERSION_FULL\s+"Patch\s+(\d+)\.(\d+)') {
        throw "Could not read the version from ZBR_VERSION_FULL in src\framework.h."
    }
    $loadMajor = [int]$Matches[1]
    $loadMinor = [int]$Matches[2] + 1
    $header = $header -replace '(ZBR_VERSION_FULL\s+"Patch\s+)\d+\.\d+', "`${1}$loadMajor.$loadMinor"
    # WriteAllText, not Set-Content: keeps the file UTF-8 with no BOM.
    [System.IO.File]::WriteAllText(
        (Join-Path $PSScriptRoot "src\framework.h"),
        $header,
        (New-Object System.Text.UTF8Encoding($false)))
    Write-Host "Version bumped to $loadMajor.$loadMinor"
    $Zip = $true
}


New-Item -ItemType Directory -Force "build" | Out-Null

# --- Version: written once, in ZBR_VERSION_FULL ("Patch 3.10 - ...") -----------
if ((Get-Content "src\framework.h" -Raw) -notmatch 'ZBR_VERSION_FULL\s+"Patch\s+(\d+)\.(\d+)') {
    throw "Could not read the version from ZBR_VERSION_FULL in src\framework.h."
}
$verMajor = [int]$Matches[1]
$verMinor = [int]$Matches[2]
$version = "$verMajor.$verMinor"

@"
#define T7_VER_MAJOR $verMajor
#define T7_VER_MINOR $verMinor
#define T7_VER_STRING "$verMajor.$verMinor.0.0"
"@ | Set-Content "build\version.h" -Encoding ascii

# --- Resources: icon and file version info -------------------------------------
$hasWindres = [bool](Get-Command windres -ErrorAction SilentlyContinue)
$dllResource = "src\t7patch_windows_amd64.syso"   # linked into the DLL below
$guiResource = "build\app_res.o"

function Build-Resource([string]$source, [string]$target) {
    & windres -O coff -I assets -I build -i $source -o $target
    if ($LASTEXITCODE -ne 0) { throw "windres failed for $source ($LASTEXITCODE)" }
}

if ($hasWindres) {
    Build-Resource "assets\dll.rc" $dllResource
    if (-not $NoGui) { Build-Resource "assets\app.rc" $guiResource }
} else {
    Write-Warning "windres not found: building without the icon and file version info."
    if (Test-Path $dllResource) { Remove-Item $dllResource }
}

# --- T7Patch.dll -----------------------------------------------------------------
$outDir = Split-Path -Parent $Output
if ($outDir) { New-Item -ItemType Directory -Force $outDir | Out-Null }

# Built straight with MinGW g++. It used to go through `go build
# -buildmode=c-shared`, but src\main.go is an empty wrapper and nothing calls
# into Go, so that only linked the Go runtime into the DLL - which then started
# six scheduler threads inside the game and roughly doubled the file size.
# Flags are the ones the old #cgo lines in src\main.go set (the file is gone).
$dllObjDir = "build\dll"
New-Item -ItemType Directory -Force $dllObjDir | Out-Null
Get-ChildItem $dllObjDir -Filter *.o -ErrorAction SilentlyContinue | Remove-Item

$cxxFlags = @("-std=c++20", "-O2", "-Wall", "-Wno-attributes", "-Wno-unknown-pragmas",
    "-fno-strict-aliasing",
    "-D_CRT_SECURE_NO_WARNINGS", "-DWIN32_LEAN_AND_MEAN", "-DNOMINMAX")
$ccFlags = @("-O2", "-Wall", "-Wno-attributes", "-Wno-unused-function")

$dllObjects = @()
foreach ($source in Get-ChildItem "src\*.cpp") {
    $object = Join-Path $dllObjDir ($source.BaseName + ".o")
    & g++ @cxxFlags -c $source.FullName -o $object
    if ($LASTEXITCODE -ne 0) { throw "g++ failed on $($source.Name) ($LASTEXITCODE)" }
    $dllObjects += $object
}
foreach ($source in Get-ChildItem "src\*.c") {
    $object = Join-Path $dllObjDir ($source.BaseName + ".o")
    & gcc @ccFlags -c $source.FullName -o $object
    if ($LASTEXITCODE -ne 0) { throw "gcc failed on $($source.Name) ($LASTEXITCODE)" }
    $dllObjects += $object
}
if ($hasWindres -and (Test-Path $dllResource)) { $dllObjects += $dllResource }

& g++ -shared -s -o $Output @dllObjects -static -static-libgcc -static-libstdc++ -lntdll
if ($LASTEXITCODE -ne 0) { throw "linking $Output failed ($LASTEXITCODE)" }

Write-Host "Built $Output"

# --- T7PatchSettings.exe ---------------------------------------------------------
if (-not $NoGui) {
    $guiDir = Split-Path -Parent $GuiOutput
    if ($guiDir) { New-Item -ItemType Directory -Force $guiDir | Out-Null }

    # The settings window is C++ against Win32 and GDI+; -mwindows keeps it from
    # opening a console of its own.
    # The Windows API level is set here, not in the sources: whichever standard
    # header is included before windows.h pins MinGW's XP default, which hides
    # newer APIs (GetTickCount64, SRW locks, per-monitor DPI) from any file that
    # happens to include things in the wrong order.
    $guiFlags = @(
        "-std=c++20", "-O2", "-s", "-municode", "-mwindows", "-Wall",
        "-static-libstdc++", "-static-libgcc", "-D_CRT_SECURE_NO_WARNINGS",
        "-D_WIN32_WINNT=0x0A00", "-DWINVER=0x0A00", "-Ibuild"
    )
    $guiLibs = @("-lgdiplus", "-lgdi32", "-luser32", "-ladvapi32", "-lshell32", "-lole32",
        "-lwinhttp", "-lbcrypt")   # winhttp: the settings window checks GitHub for a newer release; bcrypt: it checks the download's SHA-256
    $guiInputs = @("gui\main.cpp", "gui\config.cpp", "gui\inject.cpp", "gui\update.cpp",
        "gui\util.cpp")
    if ($hasWindres) { $guiInputs += $guiResource }

    # The settings window holds its own exe open, so the linker cannot replace
    # it: "cannot open output file ... Permission denied". Close it first.
    $guiName = [IO.Path]::GetFileNameWithoutExtension($GuiOutput)
    $openCopies = @(Get-Process -Name $guiName -ErrorAction SilentlyContinue)
    if ($openCopies.Count -gt 0) {
        Write-Host "Closing $($openCopies.Count) running $guiName..."
        $openCopies | Stop-Process -Force
        Start-Sleep -Milliseconds 400
    }
    & g++ @guiFlags @guiInputs "-o" $GuiOutput @guiLibs
    if ($LASTEXITCODE -ne 0) { throw "g++ (gui) failed ($LASTEXITCODE)" }

    Write-Host "Built $GuiOutput"
}

# --- dist\: the files to hand out ------------------------------------------------
# Only for the default location, so a custom -Output never gets files dropped
# beside it.
$distDir = Join-Path $PSScriptRoot "dist"
$packaging = $outDir -and ((Resolve-Path $outDir).Path -eq $distDir)
if ($packaging) {
    $rule = "=" * "T7 Patch $version".Length
    $notes = (Get-Content "assets\dist-readme.txt" -Raw).Replace("%VERSION%", $version).Replace("%RULE%", $rule)
    ($notes -replace "`r?`n", "`r`n") | Set-Content "dist\README.txt" -Encoding ascii -NoNewline
    Copy-Item "third_party\minhook\LICENSE.txt" "dist\LICENSE-MinHook.txt" -Force

    if ($Zip) {
        $files = @("dist\T7Patch.dll", "dist\README.txt", "dist\LICENSE-MinHook.txt")
        if (-not $NoGui) { $files += "dist\T7PatchSettings.exe" }
        $zipPath = "dist\T7Patch-$version.zip"
        Get-ChildItem "dist" -Filter "T7Patch-*.zip" | Remove-Item -Force   # older versions
        Compress-Archive -Path $files -DestinationPath $zipPath -Force
        Write-Host "Packed $zipPath"
    }
}

# --- -Load: commit the bump, push, and publish the release ---------------------
if ($Load) {
    if (-not $packaging) { throw "-Load needs the default dist\ output." }
    $tag = "v$version"
    $zipPath = "dist\T7Patch-$version.zip"
    if (-not (Test-Path $zipPath)) { throw "Expected $zipPath; the build did not produce it." }

    # Release notes: the commit subjects since the previous release.
    #
    # The tags are created by `gh release create`, which makes them on the
    # server - a clone that has never fetched them sees no tags at all, and
    # a naive fallback then lists the entire history. So fetch first.
    & git fetch --tags --quiet
    $previous = & git describe --tags --abbrev=0
    if ($LASTEXITCODE -eq 0 -and $previous) {
        $log = @(& git log --pretty=format:"- %s" "$previous..HEAD")
    } else {
        # Genuinely the first release: this commit only, never the backlog.
        $log = @(& git log --pretty=format:"- %s" -n 1)
    }
    # Drop the bump commits this script writes itself; they are not news.
    $log = @($log | Where-Object { $_ -notmatch '^- Release \d+\.\d+$' })

    $notesPath = "build\release-notes.md"
    if ($log.Count -gt 0) {
        ($log -join "`r`n") | Set-Content $notesPath -Encoding utf8
    } else {
        "T7 Patch $version" | Set-Content $notesPath -Encoding utf8
    }

    & git add "src\framework.h"
    if ($LASTEXITCODE -ne 0) { throw "git add failed ($LASTEXITCODE)" }
    & git commit -m "Release $version"
    if ($LASTEXITCODE -ne 0) { throw "git commit failed ($LASTEXITCODE)" }
    & git push
    if ($LASTEXITCODE -ne 0) { throw "git push failed ($LASTEXITCODE) - the release was not created." }
    # The commit just pushed. Without --target, gh tags the tip of the
    # default branch on the server, which is a different commit whenever this
    # is run from another branch or the default branch moved meanwhile.
    $releaseCommit = (& git rev-parse HEAD).Trim()
    if ($LASTEXITCODE -ne 0) { throw "git rev-parse failed ($LASTEXITCODE)" }

    # gh refuses when no default repository is set, so name it outright.
    # Derived from the origin remote: no hardcoded owner, and a fork works.
    $originUrl = & git remote get-url origin
    if ($LASTEXITCODE -ne 0) { throw "could not read the 'origin' remote." }
    if ($originUrl -notmatch 'github\.com[:/](?<owner>[^/]+)/(?<name>[^/]+?)(\.git)?\s*$') {
        throw "could not work out the GitHub repository from '$originUrl'."
    }
    $repo = "$($Matches['owner'])/$($Matches['name'])"

    # Not a draft and not a prerelease: releases/latest skips both, and the
    # settings window asks for exactly that endpoint.
    # The loose binaries go up beside the zip so the settings window can
    # update itself with a plain download - it has no unzip of its own.
    & gh release create $tag $zipPath $Output $GuiOutput --repo $repo --target $releaseCommit --title "T7 Patch $version" --notes-file $notesPath
    if ($LASTEXITCODE -ne 0) { throw "gh release create failed ($LASTEXITCODE)" }

    Write-Host "Released $tag -> https://github.com/$repo/releases/tag/$tag"
}
