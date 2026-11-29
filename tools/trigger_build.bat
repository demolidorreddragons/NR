@echo off
REM Trigger GitHub Actions self-hosted runner build & deploy for PS4 Neural Engine
REM Usage: trigger_build.bat [PS4_IP] [FTP_USER] [FTP_PASS] [DEPLOY:true/false] [BRANCH]

set PS4_IP=%~1
set FTP_USER=%~2
set FTP_PASS=%~3
set DEPLOY=%~4
set BRANCH=%~5

if "%PS4_IP%"=="" set PS4_IP=192.168.0.17
if "%FTP_USER%"=="" set FTP_USER=ftp
if "%FTP_PASS%"=="" set FTP_PASS=
if "%DEPLOY%"=="" set DEPLOY=true
if "%BRANCH%"=="" set BRANCH=main

set REPO=demolidorreddragons/NR
set WORKFLOW=build_deploy_ps4.yml

echo === Trigger PS4 Neural Engine Build ===
echo Repo:      %REPO%
echo Workflow:  %WORKFLOW%
echo PS4 IP:    %PS4_IP%
echo FTP User:  %FTP_USER%
echo Deploy:    %DEPLOY%
echo Branch:    %BRANCH%
echo.

REM Verificar gh CLI
where gh >nul 2>&1
if %errorlevel% neq 0 (
    echo ERRO: GitHub CLI (gh) nao encontrado.
    echo Instale: winget install GitHub.cli
    exit /b 1
)

REM Verificar autenticação
gh auth status >nul 2>&1
if %errorlevel% neq 0 (
    echo ERRO: Nao autenticado no GitHub CLI.
    echo Rode: gh auth login
    exit /b 1
)

REM Preparar JSON inputs
set INPUTS={"ps4_ip":"%PS4_IP%","ftp_user":"%FTP_USER%","ftp_pass":"%FTP_PASS%","deploy":%DEPLOY%}

echo Disparando workflow...
gh workflow run %WORKFLOW% --repo %REPO% --ref %BRANCH% --json %INPUTS%

if %errorlevel% neq 0 (
    echo ERRO: Falha ao disparar workflow
    exit /b 1
)

echo.
echo Workflow disparado! Acompanhe em:
echo   https://github.com/%REPO%/actions
echo.
echo Quer ver os logs ao vivo? (s/N)
set /p RESP=
if /i "%RESP%"=="s" (
    echo Buscando run ID...
    timeout /t 3 >nul
    for /f "tokens=*" %%i in ('gh run list --repo %REPO% --workflow %WORKFLOW% --branch %BRANCH% --limit 1 --json databaseId -q ".[0].databaseId"') do set RUN_ID=%%i
    if defined RUN_ID (
        echo Acompanhando run #%RUN_ID%...
        gh run watch %RUN_ID% --repo %REPO%
    ) else (
        echo Nao foi possivel obter run ID
    )
)