<#
.SYNOPSIS
    Deploy PS4 Neural Engine to GitHub (demolidorreddragons/NR)
.DESCRIPTION
    Initializes git, commits all files, pushes to feature/gcn8-numeric-kernels branch
.NOTES
    Requires: git installed, GitHub PAT with repo scope
    Run once from project root: C:\Users\Deniz\Desktop\teste
#>

param(
    [Parameter(Mandatory=$true)]
    [string]$GitHubToken,

    [string]$RepoOwner = "demolidorreddragons",
    [string]$RepoName = "NR",
    [string]$Branch = "feature/gcn8-numeric-kernels",
    [string]$ProjectPath = "C:\Users\Deniz\Desktop\teste"
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

Write-Host "=== PS4 Neural Engine - GitHub Deploy ===" -ForegroundColor Cyan
Write-Host "Repo: $RepoOwner/$RepoName" -ForegroundColor Gray
Write-Host "Branch: $Branch" -ForegroundColor Gray
Write-Host "Path: $ProjectPath" -ForegroundColor Gray
Write-Host ""

# Check git
if (-not (Get-Command git -ErrorAction SilentlyContinue)) {
    Write-Error "git not found. Install Git for Windows first."
    exit 1
}

Set-Location $ProjectPath

# Initialize if needed
if (-not (Test-Path ".git")) {
    Write-Host "Initializing git repository..." -ForegroundColor Yellow
    git init
    git config user.name "deniz"
    git config user.email "deniz@local"
}

# Create .gitignore
$gitignore = @"
# Build artifacts
build/
*.prx
*.elf
*.o
*.a
*.so
*.dll
*.lib

# Shaders (compiled)
shaders/*.spv
shaders/*.sb

# Model weights (large binary)
models/*.bin
models/WEIGHTS_*.bin

# IDE
.vscode/
.idea/
*.swp
*.swo

# OS
Thumbs.db
.DS_Store

# Temporary
*.tmp
*.temp
*.log
"@
$gitignore | Out-File -FilePath ".gitignore" -Encoding utf8

# Add all
Write-Host "Adding files..." -ForegroundColor Yellow
git add -A

# Check status
$status = git status --porcelain
if (-not $status) {
    Write-Host "No changes to commit." -ForegroundColor Green
    exit 0
}

Write-Host "Files to commit:" -ForegroundColor Gray
git status --short

# Commit
$commitMsg = @"
PS4 Neural Engine: DLSS-NR 310.8.3 implementation for PS4 Pro

- OpenDLSS-NR model: 71 blocks, 153 tensors, 147MB (FP16)
- 7 validated compute kernels (GEMM, Conv2D, Pointwise, LayerNorm, Attention, PixelShuffle, FP8)
- Framebuffer capture with title-specific adapters (Decima, Unreal, Unity, Generic)
- Async compute backend with GNM synchronization
- Neural inference engine with manifest-driven execution
- Telemetry system for performance profiling
- GoldHEN PRX with controller chord UI

Target: PS4 Pro FW 14.02 + GoldHEN 2.4b18.14
"@
git commit -m $commitMsg

# Add remote if needed
$remoteUrl = "https://$GitHubToken@github.com/$RepoOwner/$RepoName.git"
if (-not (git remote get-url origin 2>$null)) {
    Write-Host "Adding remote origin..." -ForegroundColor Yellow
    git remote add origin $remoteUrl
} else {
    git remote set-url origin $remoteUrl
}

# Push
Write-Host "Pushing to $Branch..." -ForegroundColor Yellow
git push -u origin HEAD:$Branch --force

Write-Host ""
Write-Host "=== Deploy Complete ===" -ForegroundColor Green
Write-Host "Branch: $Branch" -ForegroundColor Gray
Write-Host "URL: https://github.com/$RepoOwner/$RepoName/tree/$Branch" -ForegroundColor Gray