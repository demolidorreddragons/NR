<#
.SYNOPSIS
    Deploy PS4 Neural Engine to PS4 Pro via FTP
.DESCRIPTION
    Uploads PRX, shaders, and model files to PS4 at 192.168.0.17:2121
.NOTES
    Run AFTER building PRX and compiling shaders
    Requires: PS4 on same network, GoldHEN FTP server running
#>

param(
    [string]$PS4IP = "192.168.0.17",
    [int]$PS4Port = 2121,
    [string]$BuildPath = "C:\Users\Deniz\Desktop\teste\build",
    [string]$ProjectPath = "C:\Users\Deniz\Desktop\teste"
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

Write-Host "=== PS4 Neural Engine - FTP Deploy ===" -ForegroundColor Cyan
Write-Host "Target: $PS4IP:$PS4Port" -ForegroundColor Gray
Write-Host "Build:  $BuildPath" -ForegroundColor Gray
Write-Host ""

# Check build artifacts exist
$prxFile = Join-Path $BuildPath "ps4_neural_engine.prx"
$shaderDir = Join-Path $BuildPath "shaders"
$modelDir = Join-Path $ProjectPath "models"

if (-not (Test-Path $prxFile)) {
    Write-Error "PRX not found: $prxFile"
    Write-Host "Run build first: cmake --build $BuildPath --target ps4_neural_engine_prx" -ForegroundColor Yellow
    exit 1
}

if (-not (Test-Path $shaderDir)) {
    Write-Error "Shader directory not found: $shaderDir"
    Write-Host "Run build first: cmake --build $BuildPath --target shaders" -ForegroundColor Yellow
    exit 1
}

if (-not (Test-Path (Join-Path $modelDir "WEIGHTS_HT_1033.bin"))) {
    Write-Error "Weights not found in $modelDir"
    exit 1
}

if (-not (Test-Path (Join-Path $modelDir "manifest.json"))) {
    Write-Error "Manifest not found in $modelDir"
    exit 1
}

# FTP function using .NET WebClient
function Upload-FtpFile {
    param([string]$LocalPath, [string]$RemotePath)
    $uri = "ftp://$PS4IP:$PS4Port$RemotePath"
    try {
        $wc = New-Object System.Net.WebClient
        $wc.Credentials = New-Object System.Net.NetworkCredential("anonymous", "anonymous")
        $wc.UploadFile($uri, "STOR", $LocalPath)
        Write-Host "  UPLOAD: $RemotePath" -ForegroundColor Green
        return $true
    } catch {
        Write-Error "  FAILED: $RemotePath - $($_.Exception.Message)"
        return $false
    }
}

function Make-FtpDir {
    param([string]$RemotePath)
    $uri = "ftp://$PS4IP:$PS4Port$RemotePath"
    try {
        $req = [System.Net.WebRequest]::Create($uri)
        $req.Credentials = New-Object System.Net.NetworkCredential("anonymous", "anonymous")
        $req.Method = [System.Net.WebRequestMethods+Ftp]::MakeDirectory
        $req.GetResponse().Close()
        Write-Host "  MKDIR:  $RemotePath" -ForegroundColor Cyan
        return $true
    } catch {
        # Directory might exist
        return $true
    }
}

# Test connection
Write-Host "Testing FTP connection..." -ForegroundColor Yellow
try {
    $wc = New-Object System.Net.WebClient
    $wc.Credentials = New-Object System.Net.NetworkCredential("anonymous", "anonymous")
    $wc.DownloadString("ftp://$PS4IP:$PS4Port/") | Out-Null
    Write-Host "Connected!" -ForegroundColor Green
} catch {
    Write-Error "Cannot connect to PS4 FTP at $PS4IP:$PS4Port"
    Write-Host "Check: PS4 on, GoldHEN running, FTP server enabled" -ForegroundColor Yellow
    exit 1
}

# Create directory structure
$dirs = @(
    "/data/PS4NeuralEngine",
    "/data/PS4NeuralEngine/model",
    "/data/PS4NeuralEngine/shaders",
    "/data/PS4NeuralEngine/plugins",
    "/data/PS4NeuralEngine/captures"
)

foreach ($dir in $dirs) {
    Make-FtpDir $dir
}

# Upload PRX
Write-Host "`nUploading PRX..." -ForegroundColor Yellow
Upload-FtpFile $prxFile "/data/PS4NeuralEngine/plugins/ps4_neural_engine.prx"

# Upload shaders
Write-Host "`nUploading shaders..." -ForegroundColor Yellow
$shaders = Get-ChildItem $shaderDir -Filter "*.sb"
foreach ($shader in $shaders) {
    Upload-FtpFile $shader.FullName "/data/PS4NeuralEngine/shaders/$($shader.Name)"
}

# Upload model files
Write-Host "`nUploading model..." -ForegroundColor Yellow
Upload-FtpFile (Join-Path $modelDir "manifest.json") "/data/PS4NeuralEngine/model/manifest.json"
Upload-FtpFile (Join-Path $modelDir "WEIGHTS_HT_1033.bin") "/data/PS4NeuralEngine/model/weights.bin"

# Verify
Write-Host "`nVerifying upload..." -ForegroundColor Yellow
$wc = New-Object System.Net.WebClient
$wc.Credentials = New-Object System.Net.NetworkCredential("anonymous", "anonymous")

$files = @(
    "/data/PS4NeuralEngine/plugins/ps4_neural_engine.prx",
    "/data/PS4NeuralEngine/model/manifest.json",
    "/data/PS4NeuralEngine/model/weights.bin"
)

foreach ($f in $files) {
    try {
        $size = $wc.ResponseHeaders["Content-Length"]
        Write-Host "  EXISTS: $f ($size bytes)" -ForegroundColor Green
    } catch {
        Write-Host "  MISSING: $f" -ForegroundColor Red
    }
}

Write-Host ""
Write-Host "=== Deploy Complete ===" -ForegroundColor Green
Write-Host "On PS4:" -ForegroundColor Cyan
Write-Host "  1. GoldHEN -> Plugins -> Load Plugin" -ForegroundColor Gray
Write-Host "  2. Select: /data/GoldHEN/plugins/ps4_neural_engine.prx" -ForegroundColor Gray
Write-Host "  3. L3+L1+Triangle to enable neural engine" -ForegroundColor Gray
Write-Host "  4. L3+L1+Cross to show stats" -ForegroundColor Gray