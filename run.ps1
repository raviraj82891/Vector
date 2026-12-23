# One-command launcher for VectorDB
# 1. Ensures deps are downloaded
# 2. Builds if server.exe is missing or stale
# 3. Launches server
# 4. Opens browser
$ErrorActionPreference = "Stop"

$srcDir = $PSScriptRoot

# Step 1: Ensure dependencies
$depsDir = Join-Path $srcDir "deps"
if (-not (Test-Path (Join-Path $depsDir "httplib.h")) -or
    -not (Test-Path (Join-Path $depsDir "json.hpp"))) {
    Write-Host "[1/3] Downloading dependencies..." -ForegroundColor Cyan
    & (Join-Path $srcDir "setup.ps1")
} else {
    Write-Host "[1/3] Dependencies OK" -ForegroundColor Green
}

# Step 2: Build if needed
$serverExe = Join-Path $srcDir "server.exe"
$serverSrc = Join-Path $srcDir "server.cpp"

$needsBuild = $false
if (-not (Test-Path $serverExe)) {
    $needsBuild = $true
} else {
    $exeTime = (Get-Item $serverExe).LastWriteTime
    $srcTime = (Get-Item $serverSrc).LastWriteTime
    if ($srcTime -gt $exeTime) {
        $needsBuild = $true
    }
}

if ($needsBuild) {
    Write-Host "[2/3] Building server..." -ForegroundColor Cyan
    & (Join-Path $srcDir "build.ps1")
    if (-not (Test-Path $serverExe)) {
        Write-Host "[ERROR] Build failed — server.exe not found" -ForegroundColor Red
        exit 1
    }
} else {
    Write-Host "[2/3] server.exe is up to date" -ForegroundColor Green
}

# Step 3: Launch
Write-Host "[3/3] Starting server..." -ForegroundColor Cyan
Write-Host ""

# Open browser once the server is actually listening
$job = Start-Job -ScriptBlock {
    $url = "http://localhost:8080/api/stats"
    for ($i = 0; $i -lt 20; $i++) {
        Start-Sleep -Milliseconds 500
        try {
            $res = Invoke-WebRequest -Uri $url -UseBasicParsing -TimeoutSec 2 -ErrorAction Stop
            if ($res.StatusCode -eq 200) {
                Start-Process "http://localhost:8080"
                return
            }
        } catch {
            # keep retrying until server is up
        }
    }
}

# Run server from project root (blocks until Ctrl+C)
Push-Location $srcDir
try {
    & $serverExe
} finally {
    Pop-Location
    Remove-Job $job -Force -ErrorAction SilentlyContinue
}
