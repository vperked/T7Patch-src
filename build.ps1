# Builds T7Patch.dll with the Go toolchain (cgo + MinGW-w64 GCC), plus the
# T7PatchSettings.exe settings window (C++/Win32), and gathers the result into
# dist\ ready to hand out.
#
# Requirements: Go 1.21+ and a 64-bit MinGW-w64 GCC (e.g. TDM-GCC, MSYS2
# mingw-w64-x86_64-gcc or WinLibs) with g++ and windres on PATH. Without windres
# the build still works, just without the icon and file version info.
#
#   .\build.ps1                 -> dist\T7Patch.dll, dist\T7PatchSettings.exe,
#                                  dist\README.txt, dist\LICENSE-MinHook.txt
#   .\build.ps1 -Zip            -> also dist\T7Patch-<version>.zip
#   .\build.ps1 -NoGui          -> skip the settings window
#   .\build.ps1 -Output C:\x.dll  (custom paths skip the dist packaging)
#
# Intermediate files (version header, compiled resources) go to build\.

param(
    [string]$Output = "dist\T7Patch.dll",
    [string]$GuiOutput = "dist\T7PatchSettings.exe",
    [switch]$NoGui,
    [switch]$Zip
)

$ErrorActionPreference = "Stop"
Set-Location $PSScriptRoot

foreach ($tool in "go", "gcc", "g++") {
    if (-not (Get-Command $tool -ErrorAction SilentlyContinue)) {
        throw "'$tool' was not found on PATH."
    }
}

$env:CGO_ENABLED = "1"
$env:GOOS = "windows"
$env:GOARCH = "amd64"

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
$dllResource = "src\t7patch_windows_amd64.syso"   # Go links any .syso in the package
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

go build -buildmode=c-shared -trimpath -ldflags "-s -w" -o $Output ./src
if ($LASTEXITCODE -ne 0) { throw "go build failed ($LASTEXITCODE)" }

# -buildmode=c-shared also writes a C header for Go exports; T7Patch has none.
$header = [System.IO.Path]::ChangeExtension($Output, ".h")
if (Test-Path $header) { Remove-Item $header }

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
        "-D_WIN32_WINNT=0x0A00", "-DWINVER=0x0A00"
    )
    $guiLibs = @("-lgdiplus", "-lgdi32", "-luser32", "-ladvapi32", "-lshell32", "-lole32",
        "-lwinhttp")   # winhttp: the settings window checks GitHub for a newer release
    $guiInputs = @("gui\main.cpp", "gui\config.cpp", "gui\inject.cpp")
    if ($hasWindres) { $guiInputs += $guiResource }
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
        Compress-Archive -Path $files -DestinationPath $zipPath -Force
        Write-Host "Packed $zipPath"
    }
}
