<#
.SYNOPSIS
    Trigger GitHub Actions self-hosted runner build & deploy for PS4 Neural Engine
.DESCRIPTION
    Chama o workflow 'build_deploy_ps4' no GitHub Actions.
    O runner self-hosted (Linux com OpenOrbis + GoldHEN SDK) compila e faz deploy FTP no PS4.
.PARAMETER Ps4Ip
    IP do PS4 (porta FTP 2121). Default: 192.168.0.17
.PARAMETER FtpUser
    Usuário FTP. Default: ftp
.PARAMETER FtpPass
    Senha FTP. Default: vazio (anonymous)
.PARAMETER Deploy
    Fazer deploy após build. Default: $true
.PARAMETER Branch
    Branch para buildar. Default: main
.EXAMPLE
    .\tools\trigger_build.ps1
    .\tools\trigger_build.ps1 -Ps4Ip 192.168.1.50
    .\tools\trigger_build.ps1 -Deploy $false
#>

param(
    [string]$Ps4Ip = "192.168.0.17",
    [string]$FtpUser = "ftp",
    [string]$FtpPass = "",
    [bool]$Deploy = $true,
    [string]$Branch = "main"
)

$repo = "demolidorreddragons/NR"  # AJUSTE: seu user/repo no GitHub
$workflow = "build_deploy_ps4.yml"

Write-Host "=== Trigger PS4 Neural Engine Build ===" -ForegroundColor Cyan
Write-Host "Repo:      $repo"
Write-Host "Workflow:  $workflow"
Write-Host "PS4 IP:    $Ps4Ip"
Write-Host "FTP User:  $FtpUser"
Write-Host "Deploy:    $Deploy"
Write-Host "Branch:    $Branch"
Write-Host ""

# Verificar gh CLI
if (-not (Get-Command gh -ErrorAction SilentlyContinue)) {
    Write-Error "GitHub CLI (gh) não encontrado. Instale: winget install GitHub.cli"
    exit 1
}

# Verificar autenticação
$auth = gh auth status 2>&1
if ($auth -notlike "*Logged in*") {
    Write-Error "Não autenticado no GitHub CLI. Rode: gh auth login"
    exit 1
}

# Preparar inputs JSON
$inputs = @{
    ps4_ip   = $Ps4Ip
    ftp_user = $FtpUser
    ftp_pass = $FtpPass
    deploy   = $Deploy
} | ConvertTo-Json -Compress

Write-Host "Disparando workflow..." -ForegroundColor Yellow

try {
    $run = gh workflow run $workflow `
        --repo $repo `
        --ref $Branch `
        --json $inputs

    Write-Host "Workflow disparado! Acompanhe em:" -ForegroundColor Green
    Write-Host "  https://github.com/$repo/actions" -ForegroundColor Cyan

    # Opcional: esperar e mostrar logs
    Write-Host ""
    Write-Host "Quer ver os logs ao vivo? (s/N)"
    $resp = Read-Host
    if ($resp -match '^[sS]') {
        Write-Host "Buscando run ID..."
        Start-Sleep 3
        $runId = gh run list --repo $repo --workflow $workflow --branch $Branch --limit 1 --json databaseId -q '.[0].databaseId'
        if ($runId) {
            Write-Host "Acompanhando run #$runId..." -ForegroundColor Cyan
            gh run watch $runId --repo $repo
        }
    }
}
catch {
    Write-Error "Erro ao disparar workflow: $_"
    exit 1
}