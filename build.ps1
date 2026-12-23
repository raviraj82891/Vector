# Build script for VectorDB server
# Detects MSVC (cl.exe) or MinGW (g++) and compiles server.cpp
$ErrorActionPreference = "Stop"

$srcDir = $PSScriptRoot
$src = Join-Path $srcDir "server.cpp"
$out = Join-Path $srcDir "server.exe"
$depsDir = Join-Path $srcDir "deps"

if (-not (Test-Path $src)) {
    Write-Host "[ERROR] server.cpp not found at $src" -ForegroundColor Red
    exit 1
}

if (-not (Test-Path (Join-Path $depsDir "httplib.h"))) {
    Write-Host "[!] Dependencies not found. Running setup.ps1..." -ForegroundColor Yellow
    & (Join-Path $srcDir "setup.ps1")
}

# Try to find MSVC cl.exe
$clPath = $null

# Check if cl.exe is already on PATH
$clOnPath = Get-Command cl.exe -ErrorAction SilentlyContinue
if ($clOnPath) {
    $clPath = $clOnPath.Source
    Write-Host "[+] Found cl.exe on PATH: $clPath"
}

# If not on PATH, try to find Visual Studio via vswhere
if (-not $clPath) {
    $vsWhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    if (Test-Path $vsWhere) {
        $vsPath = & $vsWhere -latest -property installationPath 2>$null
        if ($vsPath) {
            # Source vcvars64.bat to set up MSVC environment
            $vcvarsPath = Join-Path $vsPath "VC\Auxiliary\Build\vcvars64.bat"
            if (Test-Path $vcvarsPath) {
                Write-Host "[*] Setting up MSVC environment from Visual Studio..."
                # Run vcvars and capture environment
                $envBefore = cmd /c "`"$vcvarsPath`" >nul 2>&1 && set" 2>$null
                foreach ($line in $envBefore) {
                    if ($line -match '^([^=]+)=(.*)$') {
                        [Environment]::SetEnvironmentVariable($matches[1], $matches[2], 'Process')
                    }
                }
                $clOnPath = Get-Command cl.exe -ErrorAction SilentlyContinue
                if ($clOnPath) {
                    $clPath = $clOnPath.Source
                    Write-Host "[+] Found cl.exe: $clPath"
                }
            }
        }
    }
}

# Try MinGW g++
$gppExe = "g++.exe"
if (-not $clPath) {
    $candidateGpps = @(
        "C:\w64devkit\bin\g++.exe",
        "C:\Program Files\CodeBlocks\MinGW\bin\g++.exe",
        "C:\mingw64\bin\g++.exe"
    )
    foreach ($cand in $candidateGpps) {
        if (Test-Path $cand) {
            $gppPath = $cand
            $gppExe = $cand
            if ($cand.Contains("w64devkit")) {
                $env:PATH = "C:\w64devkit\bin;$env:PATH"
            }
            Write-Host "[+] Found MinGW-w64 g++: $gppPath"
            break
        }
    }
    if (-not $gppPath) {
        $gppOnPath = Get-Command g++.exe -ErrorAction SilentlyContinue
        if ($gppOnPath) {
            $gppPath = $gppOnPath.Source
            $gppExe = $gppPath
            Write-Host "[+] Found g++: $gppPath"
        }
    }
}

if (-not $clPath -and -not $gppPath) {
    Write-Host ""
    Write-Host "[ERROR] No C++ compiler found!" -ForegroundColor Red
    Write-Host ""
    Write-Host "  Please install one of:" -ForegroundColor Yellow
    Write-Host "    1. Visual Studio Build Tools (with C++ workload)"
    Write-Host "       https://visualstudio.microsoft.com/downloads/#build-tools"
    Write-Host "    2. MinGW-w64 (add bin/ to PATH)"
    Write-Host "       https://www.mingw-w64.org/"
    Write-Host ""
    Write-Host "  Then re-run this script."
    exit 1
}

Write-Host ""
Write-Host "[*] Compiling server.cpp..." -ForegroundColor Cyan

if ($clPath) {
    # MSVC build
    Write-Host "    Using MSVC (cl.exe)"
    $env:INCLUDE = "$depsDir;$($env:INCLUDE)"
    & cl.exe /EHsc /std:c++17 /O2 /Fe:"$out" "$src" /link ws2_32.lib advapi32.lib
    if ($LASTEXITCODE -ne 0) {
        Write-Host "[ERROR] MSVC compilation failed" -ForegroundColor Red
        exit 1
    }
} else {
    # MinGW build
    Write-Host "    Using MinGW ($gppExe)"
    & $gppExe -std=c++17 -O2 -o "$out" "$src" -I"$depsDir" -lws2_32
    if ($LASTEXITCODE -ne 0) {
        Write-Host "[ERROR] MinGW compilation failed" -ForegroundColor Red
        exit 1
    }
}

Write-Host ""
Write-Host "[OK] Build successful: $out" -ForegroundColor Green
Write-Host "     Run with: .\server.exe"
