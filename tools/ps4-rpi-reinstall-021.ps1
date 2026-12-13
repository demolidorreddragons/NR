$ErrorActionPreference = "Stop"
# Authorized one-title reinstall: PNEU00001 only, exact staged 0.21 PKG only.
$TitleId = "PNEU00001"
$PkgName = "DLSZIKA-experimental-0.21.pkg"
$ExpectedBytes = 7077888
$ExpectedSha256 = "fb7f7dc7b27363f17f822b6d3987c7e12ba0a1cb70ead95d7a00d7f094893120"
if ($env:CONFIRM_REINSTALL -ne "REINSTALL-0.21") { throw "Explicit REINSTALL-0.21 confirmation is required." }
if (-not $env:PS4_IP) { throw "PS4_IP Actions variable is missing." }
$ip = $null
if (-not [System.Net.IPAddress]::TryParse($env:PS4_IP,[ref]$ip) -or $ip.AddressFamily -ne [System.Net.Sockets.AddressFamily]::InterNetwork) { throw "PS4_IP must be a literal IPv4 address." }
if (-not $env:RUNNER_TEMP -or -not $env:GITHUB_RUN_ID) { throw "Unique evidence location is missing." }
$root = Join-Path $env:RUNNER_TEMP ("nr-rpi-reinstall-" + $env:GITHUB_RUN_ID)
if (Test-Path -LiteralPath $root) { throw "Refusing evidence overwrite." }
New-Item -ItemType Directory -Path $root -Force | Out-Null
$pkg = Join-Path $root $PkgName
$creds = "anonymous:anonymous@example.com"
function Get-FtpFile([string]$RemotePath,[string]$LocalPath) {
  $url = "ftp://$($env:PS4_IP):2121$RemotePath"
  $out = & curl.exe --fail --silent --show-error --ftp-pasv --user $creds --output $LocalPath $url 2>&1
  if ($LASTEXITCODE -ne 0) { throw "FTP GET failed for ${RemotePath}: $out" }
}
function Assert-Pkg([string]$Path,[string]$Label) {
  $size = (Get-Item -LiteralPath $Path).Length
  $hash = (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant()
  Write-Host "${Label}_BYTES=$size"
  Write-Host "${Label}_SHA256=$hash"
  if ($size -ne $ExpectedBytes -or $hash -ne $ExpectedSha256) { throw "$Label identity mismatch; refusing mutation." }
}
# 1) Verify exact staged package before any mutation.
Get-FtpFile "/data/pkg/$PkgName" $pkg
Assert-Pkg $pkg "STAGED_PKG"
$base = "http://$($env:PS4_IP):12800"
function Invoke-Rpi([string]$Path,[string]$Method,[string]$Body=$null,[int]$TimeoutMs=10000) {
  $request = [System.Net.HttpWebRequest]::Create($base + $Path)
  $request.Method = $Method; $request.Proxy = $null; $request.AllowAutoRedirect = $false
  $request.Timeout = $TimeoutMs; $request.ReadWriteTimeout = $TimeoutMs
  if ($Method -eq "POST") {
    $bytes = [Text.Encoding]::UTF8.GetBytes($Body)
    $request.ContentType = "application/json"; $request.ContentLength = $bytes.Length
    $stream = $request.GetRequestStream()
    try { $stream.Write($bytes,0,$bytes.Length) } finally { $stream.Dispose() }
  }
  try { $response = [System.Net.HttpWebResponse]$request.GetResponse() }
  catch [System.Net.WebException] {
    if ($_.Exception.Response) { $response = [System.Net.HttpWebResponse]$_.Exception.Response }
    else { throw "RPI $Method $Path unreachable. Open GoldHEN Package Installer in the foreground and retry. $($_.Exception.GetBaseException().Message)" }
  }
  try {
    $reader = New-Object IO.StreamReader($response.GetResponseStream())
    try { $text = $reader.ReadToEnd() } finally { $reader.Dispose() }
    return [pscustomobject]@{status=[int]$response.StatusCode;body=$text}
  } finally { $response.Dispose() }
}
function Get-Exists {
  $r = Invoke-Rpi "/api/is_exists" "POST" ('{"title_id":"' + $TitleId + '"}')
  if ($r.status -ne 200) { throw "is_exists HTTP $($r.status): $($r.body)" }
  $j = $r.body | ConvertFrom-Json
  if ($j.status -ne "success") { throw "is_exists failed: $($r.body)" }
  return [bool]$j.exists
}
# 2) Confirm RPI receiver identity (GoldHEN Package Installer foreground).
$api = Invoke-Rpi "/api" "GET"
if (-not (($api.status -in @(400,405)) -and ($api.body -match 'Unsupported method|"fail"'))) { throw "RPI fingerprint not confirmed: HTTP $($api.status) $($api.body)" }
Write-Host "RPI_BACKEND=RPI_API_CONFIRMED"
$existsBefore = Get-Exists
Write-Host "TITLE_EXISTS_BEFORE=$($existsBefore.ToString().ToLowerInvariant())"
# 3) Uninstall only PNEU00001, then prove absence.
if ($existsBefore) {
  $u = Invoke-Rpi "/api/uninstall_game" "POST" ('{"title_id":"' + $TitleId + '"}') 30000
  Write-Host "UNINSTALL_HTTP=$($u.status)"
  Write-Host "UNINSTALL_RESPONSE=$($u.body)"
  if ($u.status -ne 200) { throw "uninstall_game failed." }
  $deadline = [DateTime]::UtcNow.AddMinutes(3)
  while ([DateTime]::UtcNow -lt $deadline) {
    Start-Sleep -Seconds 3
    if (-not (Get-Exists)) { break }
  }
  if (Get-Exists) { throw "Title still exists after uninstall; refusing install." }
}
Write-Host "TITLE_EXISTS_AFTER_UNINSTALL=false"
# 4) Serve only the verified PKG, only to the PS4, with Range support.
$udp = New-Object System.Net.Sockets.UdpClient
try { $udp.Connect($env:PS4_IP,12800); $runnerIp = $udp.Client.LocalEndPoint.Address.ToString() } finally { $udp.Dispose() }
$port = 18080
$stopFile = Join-Path $root "stop-server"
$serverJob = Start-Job -ScriptBlock {
  param($PkgPath,$PkgName,$Port,$Ps4Ip,$StopFile)
  $listener = New-Object System.Net.Sockets.TcpListener([System.Net.IPAddress]::Any,$Port)
  $listener.Start()
  try {
    while (-not (Test-Path -LiteralPath $StopFile)) {
      if (-not $listener.Pending()) { Start-Sleep -Milliseconds 100; continue }
      $client = $listener.AcceptTcpClient()
      try {
        $remote = $client.Client.RemoteEndPoint.Address.ToString()
        $stream = $client.GetStream(); $stream.ReadTimeout = 10000; $stream.WriteTimeout = 30000
        $reader = New-Object IO.StreamReader($stream,[Text.Encoding]::ASCII,$false,4096,$true)
        $requestLine = $reader.ReadLine()
        $range = $null
        while ($true) { $line = $reader.ReadLine(); if (-not $line) { break }; if ($line -match '^Range:\s*bytes=(\d+)-(\d*)$') { $range = @([long]$Matches[1],$Matches[2]) } }
        $file = New-Object IO.FileInfo($PkgPath); $total = $file.Length
        $start = 0L; $end = $total - 1
        if ($range) { $start = $range[0]; if ($range[1]) { $end = [Math]::Min([long]$range[1],$total-1) } }
        $length = $end - $start + 1
        $ok = ($remote -eq $Ps4Ip) -and ($requestLine -match "^(GET|HEAD) /$([regex]::Escape($PkgName))(\?| HTTP/)") -and ($start -ge 0) -and ($length -gt 0)
        if (-not $ok) {
          $body = [Text.Encoding]::ASCII.GetBytes("not found")
          $head = "HTTP/1.1 404 Not Found`r`nContent-Length: $($body.Length)`r`nConnection: close`r`n`r`n"
          $hb = [Text.Encoding]::ASCII.GetBytes($head); $stream.Write($hb,0,$hb.Length); $stream.Write($body,0,$body.Length)
        } else {
          $status = if ($range) { "206 Partial Content" } else { "200 OK" }
          $head = "HTTP/1.1 $status`r`nContent-Type: application/octet-stream`r`nAccept-Ranges: bytes`r`nContent-Range: bytes $start-$end/$total`r`nContent-Length: $length`r`nConnection: close`r`n`r`n"
          $hb = [Text.Encoding]::ASCII.GetBytes($head); $stream.Write($hb,0,$hb.Length)
          if ($requestLine -notmatch '^HEAD ') {
            $fs = [IO.File]::OpenRead($PkgPath)
            try { $fs.Seek($start,[IO.SeekOrigin]::Begin) | Out-Null; $buffer = New-Object byte[] 262144; $remaining = $length
              while ($remaining -gt 0) { $n = $fs.Read($buffer,0,[Math]::Min($buffer.Length,$remaining)); if ($n -le 0) { break }; $stream.Write($buffer,0,$n); $remaining -= $n }
            } finally { $fs.Dispose() }
          }
        }
        $stream.Flush()
      } catch { } finally { $client.Dispose() }
    }
  } finally { $listener.Stop() }
} -ArgumentList $pkg,$PkgName,$port,$env:PS4_IP,$stopFile
try {
  Start-Sleep -Seconds 2
  if ($serverJob.State -ne "Running") { throw "PKG HTTP server failed to start." }
  $pkgUrl = "http://${runnerIp}:${port}/$PkgName"
  $installBody = @{type="direct";packages=@($pkgUrl)} | ConvertTo-Json -Compress
  $install = Invoke-Rpi "/api/install" "POST" $installBody 30000
  Write-Host "INSTALL_HTTP=$($install.status)"
  Write-Host "INSTALL_RESPONSE=$($install.body)"
  if ($install.status -ne 200) { throw "install failed." }
  $installJson = $install.body | ConvertFrom-Json
  if ($installJson.status -and $installJson.status -ne "success") { throw "install rejected: $($install.body)" }
  $taskId = $null
  if ($null -ne $installJson.task_id) { $taskId = [long]$installJson.task_id }
  elseif ($installJson.tasks -and $installJson.tasks.Count -gt 0) { $taskId = [long]$installJson.tasks[0] }
  Write-Host "INSTALL_TASK_ID=$taskId"
  if ($taskId -eq -1) { throw "RPI reported already installed after verified uninstall; inconsistent state." }
  # 5) Poll progress and require console-side terminal proof.
  $deadline = [DateTime]::UtcNow.AddMinutes(10)
  $installed = $false
  while ([DateTime]::UtcNow -lt $deadline) {
    if ($taskId -and $taskId -gt 0) {
      try {
        $p = Invoke-Rpi "/api/get_task_progress" "POST" ('{"task_id":' + $taskId + '}') 10000
        Write-Host "TASK_PROGRESS_HTTP=$($p.status) $($p.body)"
      } catch { Write-Host "TASK_PROGRESS_QUERY_FAILED=$($_.Exception.Message)" }
    }
    if (Get-Exists) { $installed = $true; break }
    Start-Sleep -Seconds 5
  }
  if (-not $installed) { throw "Install did not reach exists=true within timeout." }
} finally {
  New-Item -ItemType File -Path $stopFile -Force | Out-Null
  Wait-Job $serverJob -Timeout 10 | Out-Null
  Remove-Job $serverJob -Force -ErrorAction SilentlyContinue
}
Write-Host "TITLE_EXISTS_AFTER_INSTALL=true"
# 6) Installed app.pkg must be byte-identical to the exact staged PKG.
$installedPkg = Join-Path $root "installed-app.pkg"
$deadline = [DateTime]::UtcNow.AddMinutes(3)
while ($true) {
  try { Get-FtpFile "/user/app/$TitleId/app.pkg" $installedPkg; break }
  catch { if ([DateTime]::UtcNow -ge $deadline) { throw }; Start-Sleep -Seconds 5 }
}
Assert-Pkg $installedPkg "INSTALLED_PKG"
$report = [ordered]@{schema="nr.ps4.rpi-reinstall.v1";title_id=$TitleId;pkg=$PkgName;bytes=$ExpectedBytes;sha256=$ExpectedSha256;exists_before=$existsBefore;uninstalled=$existsBefore;installed=$true;installed_pkg_verified=$true;completed_utc=[DateTime]::UtcNow.ToString("o")}
[IO.File]::WriteAllText((Join-Path $root "rpi-reinstall.json"),($report | ConvertTo-Json),[Text.UTF8Encoding]::new($false))
Write-Host "RPI_REINSTALL_COMPLETE=true"
