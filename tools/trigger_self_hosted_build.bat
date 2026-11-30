@echo off
REM Trigger Self-Hosted Build - Windows Batch Version
REM Usage: trigger_self_hosted_build.bat [PS4_IP] [FTP_USER] [FTP_PASS] [DEPLOY] [BUILD_ONLY] [REPO]

setlocal enabledelayedexpansion

set PS4_IP=%~1
set FTP_USER=%~2
set FTP_PASS=%~3
set DEPLOY=%~4
set BUILD_ONLY=%~5
set REPO=%~6

if "%PS4_IP%"=="" set PS4_IP=192.168.0.17
if "%FTP_USER%"=="" set FTP_USER=ftp
if "%FTP_PASS%"=="" set FTP_PASS=
if "%DEPLOY%"=="" set DEPLOY=true
if "%BUILD_ONLY%"=="" set BUILD_ONLY=false

echo ============================================
echo  Trigger PS4 Neural Engine Build
echo ============================================
echo PS4 IP:      %PS4_IP%
echo FTP User:    %FTP_USER%
echo Deploy:      %DEPLOY%
echo Build Only:  %BUILD_ONLY%
echo.

REM Check gh CLI
where gh >nul 2>nul
if %errorlevel% neq 0 (
    echo ERROR: GitHub CLI (gh) not found.
    echo Install: winget install GitHub.cli
    exit /b 1
)

REM Determine repo
if "%REPO%"=="" (
    for /f "delims=" %%a in ('git remote get-url origin 2^>nul') do set ORIGIN_URL=%%a
    if defined ORIGIN_URL (
        echo Origin URL: %ORIGIN_URL%
        REM Extract owner/repo from URL
        for /f "tokens=2 delims=:" %%b in ("%ORIGIN_URL%") do set REPO=%%b
        set REPO=%REPO:.git=%
        echo Repo detected: %REPO%
    ) else (
        echo ERROR: Could not detect repo. Specify as 6th argument.
        exit /b 1
    )
)

REM Check auth
gh auth status >nul 2>nul
if %errorlevel% neq 0 (
    echo ERROR: Not authenticated with GitHub.
    echo Run: gh auth login
    exit /b 1
)

echo Triggering workflow...
set INPUTS={"ps4_ip":"%PS4_IP%","ftp_user":"%FTP_USER%","ftp_pass":"%FTP_PASS%","deploy":"%DEPLOY%","build_only":"%BUILD_ONLY%"}

gh api -X POST "repos/%REPO%/actions/workflows/build_deploy_ps4.yml/dispatches" -f ref="main" -f inputs="%INPUTS%"

if %errorlevel% equ 0 (
    echo.
    echo SUCCESS: Workflow triggered!
    echo.
    echo View progress: https://github.com/%REPO%/actions
) else (
    echo.
    echo ERROR: Failed to trigger workflow
    exit /b 1
)