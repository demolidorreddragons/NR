<#
.SYNOPSIS
    Trigger a build on the self-hosted runner via GitHub API

.DESCRIPTION
    Uses GitHub CLI (gh) to trigger the build_deploy_ps4 workflow on the self-hosted runner.

.PARAMETER Ps4Ip
    PS4 IP address for FTP deploy (default: 192.168.0.17)

.PARAMETER FtpUser
    FTP username (default: ftp)

.PARAMETER FtpPass
    FTP password (default: empty for anonymous)

.PARAMETER Deploy
    Whether to deploy to PS4 after build (default: $true)

.PARAMETER BuildOnly
    Only build, skip PKG creation and deploy (default: $false)

.PARAMETER Repo
    Repository in format "owner/repo" (default: current repo from git remote)

.EXAMPLE
    ./tools/trigger_self_hosted_build.ps1 -Ps4Ip "192.168.1.100" -Deploy $true

.EXAMPLE
    ./tools/trigger_self_hosted_build.ps1 -BuildOnly $true

.EXAMPLE
    ./tools/trigger_self_hosted_build.ps1 -Repo "demolidorreddragons/NR" -Ps4Ip "192.168.0.17"
#>

param(
    [string]$Ps4Ip = "192.168.0.17",
    [string]$FtpUser = "ftp",
    [string]$FtpPass = "",
    [bool]$Deploy = $true,
    [bool]$BuildOnly = $false,
    [string]$Repo = ""
)

# Verificar gh CLI
if (-not (Get-Command gh -ErrorAction SilentlyContinue)) {
    Write-Error "GitHub CLI (gh) não encontrado. Instale: winget install GitHub.cli"
    exit 1
}

# Determinar repo
if (-not $Repo) {
    $originUrl = git remote get-url origin 2>$null
    if ($originUrl -match 'github\.com[:/](.+?)(?:\.git)?$') {
        $Repo = $matches[1]
        Write-Host "Repo detectado: $Repo"
    } else {
        Write-Error "Não foi possível detectar repo. Use -Repo 'owner/repo'"
        exit 1
    }
}

# Verificar autenticação
$authStatus = gh auth status 2>&1
if ($authStatus -notmatch 'Logged in') {
    Write-Error "Não autenticado no GitHub. Execute: gh auth login"
    exit 1
}

Write-Host "=== Triggering Build on Self-Hosted Runner ===" -ForegroundColor Cyan
Write-Host "Repo: $Repo"
Write-Host "PS4 IP: $Ps4Ip"
Write-Host "Deploy: $Deploy"
Write-Host "Build Only: $BuildOnly"
Write-Host ""

# Trigger workflow
$workflowFile = "build_deploy_ps4.yml"
$inputs = @{
    ps4_ip = $Ps4Ip
    ftp_user = $FtpUser
    ftp_pass = $FtpPass
    deploy = $Deploy.ToString().ToLower()
    build_only = $BuildOnly.ToString().ToLower()
}

$inputJson = $inputs | ConvertTo-Json -Compress

Write-Host "Triggering workflow: $workflowFile"
Write-Host "Inputs: $inputJson"

try {
    $run = gh api -X POST "repos/$Repo/actions/workflows/$workflowFile/dispatches" `
        -f ref="main" `
        -f inputs="$inputJson"

    Write-Host "✅ Workflow triggered successfully!" -ForegroundColor Green
    Write-Host ""
    Write-Host "Ver progresso em: https://github.com/$Repo/actions" -ForegroundColor Cyan

    # Opcional: esperar e mostrar status
    Write-Host ""
    Write-Host "Aguardando workflow iniciar..." -ForegroundColor Yellow
    Start-Sleep -Seconds 5

    $runs = gh api "repos/$Repo/actions/workflows/$workflowFile/runs" --jq '.workflow_runs[0] | {id, status, conclusion, html_url, created_at}'
    if ($runs) {
        $runInfo = $runs | ConvertFrom-Json
        Write-Host "Run ID: $($runInfo.id)"
        Write-Host "Status: $($runInfo.status)"
        Write-Host "URL: $($runInfo.html_url)"
    }
}
catch {
    Write-Error "Falha ao triggerar workflow: $($_.Exception.Message)"
    exit 1
}