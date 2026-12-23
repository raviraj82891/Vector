# PowerShell script to download header-only dependencies
$ErrorActionPreference = "Stop"

$depsDir = Join-Path $PSScriptRoot "deps"
if (-not (Test-Path $depsDir)) {
    New-Item -ItemType Directory -Path $depsDir | Out-Null
    Write-Host "[+] Created deps/ directory"
}

# cpp-httplib (single header HTTP server + client)
$httplibPath = Join-Path $depsDir "httplib.h"
if (-not (Test-Path $httplibPath)) {
    Write-Host "[*] Downloading cpp-httplib v0.14.3 (httplib.h)..."
    $url = "https://raw.githubusercontent.com/yhirose/cpp-httplib/v0.14.3/httplib.h"
    Invoke-WebRequest -Uri $url -OutFile $httplibPath -UseBasicParsing
    Write-Host "[+] Downloaded httplib.h"
} else {
    Write-Host "[=] httplib.h already exists"
}

# nlohmann/json (single header JSON library)
$jsonPath = Join-Path $depsDir "json.hpp"
if (-not (Test-Path $jsonPath)) {
    Write-Host "[*] Downloading nlohmann/json v3.11.3 (json.hpp)..."
    $url = "https://raw.githubusercontent.com/nlohmann/json/v3.11.3/single_include/nlohmann/json.hpp"
    Invoke-WebRequest -Uri $url -OutFile $jsonPath -UseBasicParsing
    Write-Host "[+] Downloaded json.hpp"
} else {
    Write-Host "[=] json.hpp already exists"
}

Write-Host ""
Write-Host "[OK] All dependencies ready in deps/"
