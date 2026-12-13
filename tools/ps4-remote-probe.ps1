$ErrorActionPreference = "Stop"
# Read-only remote-automation probe for the PS4 Pro.
# FTP GET/LIST only. It never connects to the payload loader or to the
# package-installer API: an empty connection can disrupt the payload
# loader, so its enabled state is read from GoldHEN's config file.
# It never writes to the console and prints only allowlisted settings.
if ($env:CONFIRM_PROBE -ne "PROBE-REMOTE") { throw "Explicit PROBE-REMOTE confirmation is required." }
if (-not $env:PS4_IP) { throw "PS4_IP Actions variable is missing." }
$ip = $null
if (-not [System.Net.IPAddress]::TryParse($env:PS4_IP,[ref]$ip) -or $ip.AddressFamily -ne [System.Net.Sockets.AddressFamily]::InterNetwork) { throw "PS4_IP must be a literal IPv4 address." }
if (-not $env:RUNNER_TEMP -or -not $env:GITHUB_RUN_ID) { throw "Unique evidence location is missing." }
$root = Join-Path $env:RUNNER_TEMP ("nr-remote-probe-" + $env:GITHUB_RUN_ID)
if (Test-Path -LiteralPath $root) { throw "Refusing evidence overwrite." }
New-Item -ItemType Directory -Path $root -Force | Out-Null
$creds = "anonymous:anonymous@example.com"

function Invoke-FtpGet([string]$RemotePath,[string]$LocalPath) {
  $url = "ftp://$($env:PS4_IP):2121$RemotePath"
  $out = & curl.exe --fail --silent --show-error --ftp-pasv --connect-timeout 10 --max-time 60 --user $creds --output $LocalPath $url 2>$null
  return ($LASTEXITCODE -eq 0)
}
function Invoke-FtpList([string]$RemoteDir) {
  $url = "ftp://$($env:PS4_IP):2121$RemoteDir"
  $out = & curl.exe --fail --silent --show-error --ftp-pasv --connect-timeout 10 --max-time 60 --user $creds $url 2>$null
  if ($LASTEXITCODE -ne 0) { return $null }
  return @($out | ForEach-Object { "$_".Trim() } | Where-Object { $_ })
}

# 1) FTP reachability + GoldHEN directory inventory (names only).
$goldhenEntries = Invoke-FtpList "/data/GoldHEN/"
if ($null -eq $goldhenEntries) { throw "FTP unreachable or /data/GoldHEN/ not listable; GoldHEN FTP server may be off." }
Write-Host "FTP_REACHABLE=true"
Write-Host "GOLDHEN_DIR_ENTRIES=$($goldhenEntries.Count)"
foreach ($name in @("config.ini","payloads.ini")) {
  Write-Host "GOLDHEN_HAS_$($name.Replace('.','_').ToUpperInvariant())=$($goldhenEntries -contains $name)"
}

# 2) Allowlisted settings from config.ini (values only when boolean/numeric).
$allow = '(?i)binloader|payloader|ftp|remote.*pkg|autorun|klog|plugin'
$settings = [ordered]@{}
$configLocal = Join-Path $root "config.ini"
if (Invoke-FtpGet "/data/GoldHEN/config.ini" $configLocal) {
  $section = ""
  foreach ($raw in [IO.File]::ReadAllLines($configLocal)) {
    $line = $raw.Trim()
    if ($line -match '^\[(.+)\]$') { $section = $Matches[1].Trim(); continue }
    if ($line -match '^([^=;#]+?)\s*=\s*(.*)$') {
      $key = $Matches[1].Trim(); $value = $Matches[2].Trim()
      if (("$section $key") -match $allow) {
        if ($value -notmatch '^(?i:true|false|yes|no|on|off|[0-9]{1,6})$') { $value = "<redacted len=$($value.Length)>" }
        $settings["$section/$key"] = $value
        Write-Host "CONFIG $section/$key=$value"
      }
    }
  }
  Write-Host "CONFIG_INI_BYTES=$((Get-Item -LiteralPath $configLocal).Length)"
} else {
  Write-Host "CONFIG_INI_PRESENT=false"
}

# 3) AutoRun payload entries (paths only, they are payload file names).
$autorun = @()
$payloadsLocal = Join-Path $root "payloads.ini"
if (Invoke-FtpGet "/data/GoldHEN/payloads.ini" $payloadsLocal) {
  foreach ($raw in [IO.File]::ReadAllLines($payloadsLocal)) {
    $line = $raw.Trim()
    if ($line -match '^(/[^=]+?)\s*=\s*([0-9]+)$') {
      $autorun += "$($Matches[1].Trim())=$($Matches[2])"
      Write-Host "AUTORUN $($Matches[1].Trim())=$($Matches[2])"
    }
  }
} else {
  Write-Host "PAYLOADS_INI_PRESENT=false"
}

# 4) Payload directory: count + only names relevant to remote control.
$payloadEntries = Invoke-FtpList "/data/payloads/"
if ($null -eq $payloadEntries) {
  Write-Host "PAYLOADS_DIR_PRESENT=false"
  $payloadEntries = @()
} else {
  Write-Host "PAYLOADS_DIR_ENTRIES=$($payloadEntries.Count)"
  foreach ($name in $payloadEntries) {
    if ($name -match '(?i)control4free|dlszika|neural|remote|package') { Write-Host "PAYLOAD_FILE=$name" }
  }
}

$report = [ordered]@{
  schema = "nr.ps4.remote-probe.v1"
  ftp_reachable = $true
  goldhen_dir_entries = $goldhenEntries.Count
  config_settings = $settings
  autorun_entries = $autorun
  payloads_dir_entries = $payloadEntries.Count
  mutation_performed = $false
  completed_utc = [DateTime]::UtcNow.ToString("o")
}
[IO.File]::WriteAllText((Join-Path $root "remote-probe.json"),($report | ConvertTo-Json -Depth 4),[Text.UTF8Encoding]::new($false))
Write-Host "REMOTE_PROBE_COMPLETE=true"
