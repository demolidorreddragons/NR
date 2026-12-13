$ErrorActionPreference = "Stop"
if (-not $env:PS4_IP) { throw "PS4_IP Actions variable is missing; refusing network access." }
$parsedAddress = $null
if (-not [System.Net.IPAddress]::TryParse($env:PS4_IP, [ref]$parsedAddress) -or $parsedAddress.AddressFamily -ne [System.Net.Sockets.AddressFamily]::InterNetwork) {
  throw "PS4_IP must be a literal IPv4 address; refusing DNS, URL injection, or non-IPv4 targets."
}
if (-not $env:RUNNER_TEMP) { throw "RUNNER_TEMP is missing." }
if (-not $env:GITHUB_RUN_ID) { throw "GITHUB_RUN_ID is missing; refusing non-unique evidence path." }
if (-not $env:COLLECTOR_COMMIT -or $env:COLLECTOR_COMMIT -notmatch '^[a-fA-F0-9]{40}$') { throw "COLLECTOR_COMMIT is missing or malformed." }
if ($env:COLLECTOR_REF -ne "main") { throw "COLLECTOR_REF must be the reviewed main branch." }
$root = Join-Path $env:RUNNER_TEMP ("nr-control-plane-preflight-" + $env:GITHUB_RUN_ID)
if (Test-Path -LiteralPath $root) { throw "Evidence directory already exists; refusing overwrite: $root" }
New-Item -ItemType Directory -Path $root -Force | Out-Null
$evidence = [System.Collections.Generic.List[object]]::new()
$base = "ftp://$($env:PS4_IP):2121"
$credential = New-Object System.Net.NetworkCredential("anonymous", "anonymous@example.com")
function New-FtpRequest([string]$remotePath, [string]$method) {
  $request = [System.Net.FtpWebRequest]::Create($base + $remotePath)
  $request.Method = $method; $request.Credentials = $credential
  $request.UsePassive = $true; $request.UseBinary = $true; $request.KeepAlive = $false
  $request.Timeout = 20000; $request.ReadWriteTimeout = 30000
  return $request
}
# Strictly read-only FTP: LIST, GETSIZE and GET. Preserve LIST bytes verbatim.
# Bounded retries are defined before first use: a single transient FTP
# failure must not end the run with no usable evidence (failure #139).
$script:MaxFtpSnapshotAttempts = 3
# Inspection #268: the required installed app.pkg still came back
# not_collected/FTP550 after the #139 retry fix. Those retries fired
# immediately, inside the same refusal window of the single-threaded
# GoldHEN FTP server, so three attempts behaved like one. Space them
# out, and give the one required snapshot more attempts than optional
# evidence. The gate is unchanged: no bytes, no pass.
$script:MaxRequiredFtpSnapshotAttempts = 5
$script:FtpRetryBackoffSeconds = @(2,5,10,15)
function Wait-FtpRetry([int]$attempt) {
  if($attempt -ge 1 -and $attempt -le $script:FtpRetryBackoffSeconds.Count) {
    Start-Sleep -Seconds $script:FtpRetryBackoffSeconds[$attempt-1]
  }
}
$script:MaxRemoteFileBytes = 16777216
function Get-LocalKey([string]$value) {
  $sha=[Security.Cryptography.SHA256]::Create()
  try { $bytes=[Text.Encoding]::UTF8.GetBytes($value); return ([BitConverter]::ToString($sha.ComputeHash($bytes))).Replace("-","").ToLowerInvariant() }
  finally { $sha.Dispose() }
}
function Save-Listing([string]$remotePath) {
  $key=Get-LocalKey $remotePath
  $destination=Join-Path $root ("listing-"+$key+".raw.bin")
  $started=[DateTime]::UtcNow.ToString("o")
  $listAttempt=0
  while($listAttempt -lt $script:MaxFtpSnapshotAttempts) {
    $listAttempt++
    if(Test-Path -LiteralPath $destination){Remove-Item -LiteralPath $destination -Force}
    if(Test-Path -LiteralPath ($destination+".partial")){Remove-Item -LiteralPath ($destination+".partial") -Force}
    try {
      $response=(New-FtpRequest $remotePath ([System.Net.WebRequestMethods+Ftp]::ListDirectoryDetails)).GetResponse()
      try {
        $sourceStream=$response.GetResponseStream()
        $output=[IO.File]::Open($destination,[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::None)
        try { $sourceStream.CopyTo($output); $output.Flush($true) }
        finally { $output.Dispose(); $sourceStream.Dispose() }
      } finally { $response.Dispose() }
      $item=Get-Item -LiteralPath $destination
      $hash=(Get-FileHash -LiteralPath $destination -Algorithm SHA256).Hash.ToLowerInvariant()
      $evidence.Add([pscustomobject]@{operation="LIST";path=$remotePath;result="ok";started_utc=$started;completed_utc=[DateTime]::UtcNow.ToString("o");attempts=$listAttempt;local_bytes=$item.Length;sha256=$hash;local_file=[IO.Path]::GetFileName($destination)})
      return
    } catch {
      $detail=$_.Exception.GetBaseException().Message
      if($listAttempt -ge $script:MaxFtpSnapshotAttempts) {
        if(Test-Path -LiteralPath $destination) {
          $partial=$destination+".partial"; Move-Item -LiteralPath $destination -Destination $partial
          $item=Get-Item -LiteralPath $partial; $hash=(Get-FileHash -LiteralPath $partial -Algorithm SHA256).Hash.ToLowerInvariant()
          $evidence.Add([pscustomobject]@{operation="LIST";path=$remotePath;result="partial";started_utc=$started;completed_utc=[DateTime]::UtcNow.ToString("o");error=$detail;attempts=$listAttempt;local_bytes=$item.Length;sha256=$hash;local_file=[IO.Path]::GetFileName($partial)})
        } else { $evidence.Add([pscustomobject]@{operation="LIST";path=$remotePath;result="unavailable";started_utc=$started;completed_utc=[DateTime]::UtcNow.ToString("o");error=$detail;attempts=$listAttempt}) }
        return
      }
      if(Test-Path -LiteralPath $destination){Remove-Item -LiteralPath $destination -Force}
      Wait-FtpRetry $listAttempt
    }
  }
}
# Directory listings are collected after the required app.pkg GET below:
# Inspection #273/#275 stayed red after #178 claimed "required first",
# but nine LIST connections (each retried) still ran before that GET, so
# it was only first among files. The required app directory listing is
# still the witness that separates "absent on the console" from "GET
# refused"; it is collected immediately after the required snapshot.

# Only NR-owned registration/PRX, app metadata and loader log are downloaded.
# A failed size probe must not discard a downloadable file: the GoldHEN FTP
# server intermittently refuses SIZE on /user/app paths (the same 550/78
# unavailability already documented for direct paths under /user/app), and a
# single transient failure on the required installed app.pkg used to end the
# whole offline inspection with no usable evidence. Snapshots are retried a
# bounded number of times; when the size probe stays unavailable the bytes
# are still read only from this exact remote path, under the same byte cap,
# and stability is proven by two consecutive GETs with equal SHA-256 instead
# of by size probes. Nothing is ever substituted from a staged or source PKG.
function Save-BoundedDownload([string]$remotePath, [string]$destination) {
  $response=(New-FtpRequest $remotePath ([System.Net.WebRequestMethods+Ftp]::DownloadFile)).GetResponse()
  try {
    $sourceStream=$response.GetResponseStream()
    $output=[IO.File]::Open($destination,[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::None)
    try {
      $buffer=New-Object byte[] 262144
      $total=[int64]0
      while(($read=$sourceStream.Read($buffer,0,$buffer.Length)) -gt 0) {
        $total+=$read
        if($total -gt $script:MaxRemoteFileBytes){throw "Remote file exceeds the 16777216-byte evidence cap."}
        $output.Write($buffer,0,$read)
      }
      $output.Flush($true)
    } finally {$output.Dispose();$sourceStream.Dispose()}
  } finally {$response.Dispose()}
  $item=Get-Item -LiteralPath $destination
  $hash=(Get-FileHash -LiteralPath $destination -Algorithm SHA256).Hash.ToLowerInvariant()
  return [pscustomobject]@{bytes=$item.Length;sha256=$hash}
}
function Save-RemoteFile([string]$remotePath, [int]$maxAttempts = $script:MaxFtpSnapshotAttempts, [switch]$GetFirst) {
  $key=Get-LocalKey $remotePath
  $destination=Join-Path $root ("file-"+$key+".raw.bin")
  $started=[DateTime]::UtcNow.ToString("o")
  $attempt=0
  $attemptErrors=[System.Collections.Generic.List[string]]::new()
  while($attempt -lt $maxAttempts) {
    $attempt++
    $remoteBefore=$null
    $remoteAfter=$null
    # GetFirst (required app.pkg only): no SIZE probe before the GET.
    # SIZE on /user/app paths is the documented 550 class, and a refused
    # probe connection must not precede -- or poison -- the one required
    # download. Stability is still proven, by the after-download SIZE
    # matching the downloaded byte count or by a second GET with equal
    # SHA-256; the bounded download still enforces the byte cap.
    $sizeProbe=$(if($GetFirst){"get_first"}else{"getsize"})
    $stage="pre_download_size"
    if(Test-Path -LiteralPath $destination){Remove-Item -LiteralPath $destination -Force}
    if(Test-Path -LiteralPath ($destination+".partial")){Remove-Item -LiteralPath ($destination+".partial") -Force}
    if(Test-Path -LiteralPath ($destination+".second")){Remove-Item -LiteralPath ($destination+".second") -Force}
    try {
      if(-not $GetFirst) {
        try {
          $sizeResponse=(New-FtpRequest $remotePath ([System.Net.WebRequestMethods+Ftp]::GetFileSize)).GetResponse()
          try {$remoteBefore=[int64]$sizeResponse.ContentLength} finally {$sizeResponse.Dispose()}
        } catch {
          $sizeProbe="getsize_unavailable"
          $remoteBefore=$null
          $attemptErrors.Add("attempt ${attempt}: pre-download SIZE refused: $($_.Exception.GetBaseException().Message)")
        }
      }
      if($null -ne $remoteBefore -and $remoteBefore -gt $script:MaxRemoteFileBytes){$evidence.Add([pscustomobject]@{operation="GET";path=$remotePath;result="skipped_size_limit";remote_bytes_before=$remoteBefore;started_utc=$started});return}
      if($sizeProbe -eq "getsize_unavailable") {
        $stage="download"
        $first=Save-BoundedDownload $remotePath $destination
        $secondDestination=$destination+".second"
        try {
          $stage="second_download"
          $second=Save-BoundedDownload $remotePath $secondDestination
        } finally {if(Test-Path -LiteralPath $secondDestination){Remove-Item -LiteralPath $secondDestination -Force}}
        $stable=($first.sha256 -eq $second.sha256 -and $first.bytes -eq $second.bytes)
        # A mismatch is a failed attempt, not a verdict: the file may
        # have changed mid-transfer (or the transfer was transiently
        # corrupt), so retry while attempts remain and only record
        # the mismatch once the bounded retries are exhausted.
        if(-not $stable -and $attempt -lt $maxAttempts) {
          if(Test-Path -LiteralPath $destination){Remove-Item -LiteralPath $destination -Force}
          Wait-FtpRetry $attempt
          continue
        }
        $evidence.Add([pscustomobject]@{operation="GET";path=$remotePath;result=$(if($stable){"ok"}else{"size_or_mutability_mismatch"});started_utc=$started;completed_utc=[DateTime]::UtcNow.ToString("o");remote_bytes_before=$remoteBefore;remote_bytes_after=$remoteAfter;local_bytes=$first.bytes;size_stable=$stable;size_probe=$sizeProbe;stability_proof="double_get_sha256_match";second_sha256=$second.sha256;attempts=$attempt;attempt_errors=@($attemptErrors);sha256=$first.sha256;local_file=[IO.Path]::GetFileName($destination)})
        return
      }
      # Capped streaming download: the previous CopyTo had no byte
      # cap, so a file growing past the evidence cap mid-download
      # bypassed it. Save-BoundedDownload throws on cap breach and
      # the outer catch records skipped_size_limit.
      $stage="download"
      $downloaded=Save-BoundedDownload $remotePath $destination
      $stage="after_download_size"
      try {
        $sizeResponse=(New-FtpRequest $remotePath ([System.Net.WebRequestMethods+Ftp]::GetFileSize)).GetResponse()
        try {$remoteAfter=[int64]$sizeResponse.ContentLength} finally {$sizeResponse.Dispose()}
      } catch {
        # Inspection #268 class: SIZE refused after a successful GET used
        # to throw away the downloaded bytes and, on the last attempt,
        # record the required app.pkg as unavailable/FTP550 even though
        # the console had just served it. Prove stability with a second
        # GET of the exact same path instead, as in the pre-SIZE fallback.
        $sizeProbe="getsize_after_unavailable"
        $remoteAfter=$null
        $attemptErrors.Add("attempt ${attempt}: after-download SIZE refused: $($_.Exception.GetBaseException().Message)")
      }
      if($sizeProbe -eq "getsize_after_unavailable") {
        $secondDestination=$destination+".second"
        try {
          $stage="second_download"
          $second=Save-BoundedDownload $remotePath $secondDestination
        } finally {if(Test-Path -LiteralPath $secondDestination){Remove-Item -LiteralPath $secondDestination -Force}}
        $stable=(($null -eq $remoteBefore -or $remoteBefore -eq $downloaded.bytes) -and $downloaded.sha256 -eq $second.sha256 -and $downloaded.bytes -eq $second.bytes)
        if(-not $stable -and $attempt -lt $maxAttempts) {
          if(Test-Path -LiteralPath $destination){Remove-Item -LiteralPath $destination -Force}
          Wait-FtpRetry $attempt
          continue
        }
        $evidence.Add([pscustomobject]@{operation="GET";path=$remotePath;result=$(if($stable){"ok"}else{"size_or_mutability_mismatch"});started_utc=$started;completed_utc=[DateTime]::UtcNow.ToString("o");remote_bytes_before=$remoteBefore;remote_bytes_after=$remoteAfter;local_bytes=$downloaded.bytes;size_stable=$stable;size_probe=$sizeProbe;stability_proof="double_get_sha256_match";second_sha256=$second.sha256;attempts=$attempt;attempt_errors=@($attemptErrors);sha256=$downloaded.sha256;local_file=[IO.Path]::GetFileName($destination)})
        return
      }
      $stable=(($null -eq $remoteBefore -or $remoteBefore -eq $remoteAfter) -and $remoteAfter -eq $downloaded.bytes)
      # Same retry rule as the double-GET fallback: a mismatch is a
      # failed attempt while retries remain.
      if(-not $stable -and $attempt -lt $maxAttempts) {
        if(Test-Path -LiteralPath $destination){Remove-Item -LiteralPath $destination -Force}
        Wait-FtpRetry $attempt
        continue
      }
      $evidence.Add([pscustomobject]@{operation="GET";path=$remotePath;result=$(if($stable){"ok"}else{"size_or_mutability_mismatch"});started_utc=$started;completed_utc=[DateTime]::UtcNow.ToString("o");remote_bytes_before=$remoteBefore;remote_bytes_after=$remoteAfter;local_bytes=$downloaded.bytes;size_stable=$stable;size_probe=$sizeProbe;attempts=$attempt;attempt_errors=@($attemptErrors);sha256=$downloaded.sha256;local_file=[IO.Path]::GetFileName($destination)})
      return
    } catch {
      $detail=$_.Exception.GetBaseException().Message
      # Stage-tagged: a bare FTP550 cannot separate SIZE refusal from
      # RETR refusal from second-GET refusal in the inspection detail.
      $attemptErrors.Add("attempt ${attempt} stage=${stage}: $detail")
      if($detail -match "exceeds the 16777216-byte evidence cap") {
        if(Test-Path -LiteralPath $destination){Remove-Item -LiteralPath $destination -Force}
        $evidence.Add([pscustomobject]@{operation="GET";path=$remotePath;result="skipped_size_limit";remote_bytes_before=$remoteBefore;started_utc=$started;error=$detail})
        return
      }
      if($attempt -ge $maxAttempts) {
        if(Test-Path -LiteralPath $destination) {
          $partial=$destination+".partial"; Move-Item -LiteralPath $destination -Destination $partial
          $item=Get-Item -LiteralPath $partial; $hash=(Get-FileHash -LiteralPath $partial -Algorithm SHA256).Hash.ToLowerInvariant()
          $evidence.Add([pscustomobject]@{operation="GET";path=$remotePath;result="partial";started_utc=$started;completed_utc=[DateTime]::UtcNow.ToString("o");remote_bytes_before=$remoteBefore;error=$detail;attempts=$attempt;attempt_errors=@($attemptErrors);local_bytes=$item.Length;sha256=$hash;local_file=[IO.Path]::GetFileName($partial)})
        } else {$evidence.Add([pscustomobject]@{operation="GET";path=$remotePath;result="unavailable";started_utc=$started;completed_utc=[DateTime]::UtcNow.ToString("o");remote_bytes_before=$remoteBefore;error=$detail;attempts=$attempt;attempt_errors=@($attemptErrors)})}
        return
      }
      if(Test-Path -LiteralPath $destination){Remove-Item -LiteralPath $destination -Force}
      Wait-FtpRetry $attempt
    }
  }
}
# Required installed app.pkg truly first: before every LIST and every
# optional/legacy/staged snapshot, with no SIZE probe before its GET
# (Inspection #268/#273/#275: FTP connections churned before it, and the
# SIZE-first attempt shape, left the one required snapshot unavailable
# while the gate correctly stayed red). Same allowlist, same exact
# path, no substitution, same stability proof and byte cap.
Save-RemoteFile "/user/app/PNEU00001/app.pkg" $script:MaxRequiredFtpSnapshotAttempts -GetFirst
# Listings next, required app directory first: its listing is the
# witness that separates "absent on the console" (listed=false, which
# no collector ordering can fix) from "GET refused" (listed=true).
$directories=@("/user/app/PNEU00001/","/data/","/data/pkg/","/data/pkg/old/","/data/pkg/old_versions/","/data/GoldHEN/","/data/GoldHEN/plugins/","/user/app/","/user/app/PNEU00004/")
foreach($remotePath in $directories){Save-Listing $remotePath}
$files=@("/data/GoldHEN/plugins.ini","/data/GoldHEN/plugins.ini.pne-tmp","/data/GoldHEN/plugins.ini.pne-backup","/data/GoldHEN/ps4_neural_engine_install.log","/data/GoldHEN/plugins/ps4_neural_engine.prx","/data/GoldHEN/plugins/ps4_neural_engine.prx.pne-release.ini","/data/GoldHEN/plugins/ps4_neural_engine.prx.pne-tmp","/data/GoldHEN/plugins/ps4_neural_engine.prx.pne-backup","/data/GoldHEN/plugins/ps4_neural_engine.prx.pne-backup.001","/user/app/PNEU00004/app.json","/user/app/PNEU00004/app.xml","/user/app/PNEU00004/app.pkg","/user/app/PNEU00001/app.json","/user/app/PNEU00001/app.xml","/user/data/pkg/PS4-Neural-Engine-015.pkg","/data/pkg/PS4-Neural-Engine-015.pkg","/data/pkg/PS4-Neural-Engine-015-7609b5d2b536.pkg","/data/pkg/PS4-Neural-Engine-015-089684400316.pkg","/data/pkg/PS4-Neural-Engine-006-dfda3a974df8.pkg","/data/pkg/PS4-Neural-Engine-006-eb68c632848b.pkg","/data/pkg/PS4-Neural-Engine-006-a3c9eb2b185e.pkg","/data/pkg/PS4-Neural-Engine-006-0f0e7060fc3d.pkg","/data/pkg/PS4-Neural-Engine-006-8d95e10d45e9.pkg","/data/Loader_Logs.txt")
foreach($remotePath in $files){ Save-RemoteFile $remotePath }
# Read GoldHEN config in memory only. Preserve hash and allowlisted boolean states; never upload raw config.
function Get-SafeGoldHENConfigSnapshot([string]$remotePath) {
  $key=Get-LocalKey $remotePath
  $destination=Join-Path $root ("private-config-"+$key+".tmp")
  $started=[DateTime]::UtcNow.ToString("o")
  $remoteBefore=$null
  try {
    $sizeResponse=(New-FtpRequest $remotePath ([System.Net.WebRequestMethods+Ftp]::GetFileSize)).GetResponse()
    try {$remoteBefore=[int64]$sizeResponse.ContentLength} finally {$sizeResponse.Dispose()}
    if($remoteBefore -gt 65536) {
      $result=[pscustomobject]@{path=$remotePath;result="skipped_size_limit";remote_bytes_before=$remoteBefore;sha256=$null;relevant_settings=@()}
      $evidence.Add([pscustomobject]@{operation="SAFE_CONFIG_GET";path=$remotePath;result="skipped_size_limit";remote_bytes_before=$remoteBefore;started_utc=$started})
      return $result
    }
    $response=(New-FtpRequest $remotePath ([System.Net.WebRequestMethods+Ftp]::DownloadFile)).GetResponse()
    try {
      $sourceStream=$response.GetResponseStream()
      $output=[IO.File]::Open($destination,[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::None)
      try {$sourceStream.CopyTo($output);$output.Flush($true)}
      finally {$output.Dispose();$sourceStream.Dispose()}
    } finally {$response.Dispose()}
    $sizeResponse=(New-FtpRequest $remotePath ([System.Net.WebRequestMethods+Ftp]::GetFileSize)).GetResponse()
    try {$remoteAfter=[int64]$sizeResponse.ContentLength} finally {$sizeResponse.Dispose()}
    $item=Get-Item -LiteralPath $destination
    $hash=(Get-FileHash -LiteralPath $destination -Algorithm SHA256).Hash.ToLowerInvariant()
    $stable=($remoteBefore -eq $remoteAfter -and $remoteAfter -eq $item.Length)
    $flags=[System.Collections.Generic.List[object]]::new()
    if($stable) {
      foreach($line in Get-Content -LiteralPath $destination) {
        if($line -match '^\s*([A-Za-z0-9_.-]+)\s*=\s*(.*?)\s*\z') {
          $name=$matches[1]
          $value=$matches[2].Trim().Trim('"')
          if($name -match '(?i)(rpi|remote|package|pkg|ftp|klog|binloader|plugin|install)') {
            $state="non_boolean_redacted"
            switch($value.ToLowerInvariant()) {
              {$_ -in @("1","true","on","yes","enabled")} {$state="enabled";break}
              {$_ -in @("0","false","off","no","disabled")} {$state="disabled";break}
            }
            $flags.Add([pscustomobject]@{key=$name;state=$state})
          }
        }
      }
    }
    $result=if($stable){"ok"}else{"size_or_mutability_mismatch"}
    $snapshot=[pscustomobject]@{path=$remotePath;result=$result;remote_bytes_before=$remoteBefore;remote_bytes_after=$remoteAfter;local_bytes=$item.Length;size_stable=$stable;sha256=$hash;relevant_settings=@($flags)}
    $evidence.Add([pscustomobject]@{operation="SAFE_CONFIG_GET";path=$remotePath;result=$result;started_utc=$started;completed_utc=[DateTime]::UtcNow.ToString("o");remote_bytes_before=$remoteBefore;remote_bytes_after=$remoteAfter;local_bytes=$item.Length;size_stable=$stable;sha256=$hash;raw_config_preserved=$false})
    return $snapshot
  } catch {
    $detail=$_.Exception.GetBaseException().Message
    $evidence.Add([pscustomobject]@{operation="SAFE_CONFIG_GET";path=$remotePath;result="unavailable";started_utc=$started;completed_utc=[DateTime]::UtcNow.ToString("o");error=$detail;raw_config_preserved=$false})
    return [pscustomobject]@{path=$remotePath;result="unavailable";error=$detail;relevant_settings=@()}
  } finally {
    if(Test-Path -LiteralPath $destination){Remove-Item -LiteralPath $destination -Force}
  }
}
$goldhenConfigSnapshot=Get-SafeGoldHENConfigSnapshot "/data/GoldHEN/config.ini"
# Safe RPI fingerprint: HTTP GET only on TCP 12800. Never probe BinLoader 9090.
$rpi=[ordered]@{host=$env:PS4_IP;port=12800;probe="GET /api; GET /api/status; optional GET /api/v2/system";mutating_requests_sent=$false;backend_fingerprint="not_confirmed";api_status=$null;api_identity=$null;observations=@()}
function Invoke-ReadOnlyHttpGet([string]$url) {
  $request=[System.Net.HttpWebRequest]::Create($url);$request.Method="GET";$request.Proxy=$null;$request.Timeout=3000;$request.ReadWriteTimeout=3000;$request.AllowAutoRedirect=$false
  try {$response=[System.Net.HttpWebResponse]$request.GetResponse()} catch [System.Net.WebException] {
    if($_.Exception.Response){$response=[System.Net.HttpWebResponse]$_.Exception.Response}else{return [pscustomobject]@{status=$null;body="";error=$_.Exception.GetBaseException().Message}}
  }
  try {$reader=New-Object System.IO.StreamReader($response.GetResponseStream());try {$body=$reader.ReadToEnd()}finally{$reader.Dispose()};if($body.Length -gt 8192){$body=$body.Substring(0,8192)};return [pscustomobject]@{status=[int]$response.StatusCode;body=$body;error=$null}} finally {$response.Dispose()}
}
$api=Invoke-ReadOnlyHttpGet "http://$($env:PS4_IP):12800/api"
$rpi.observations+= [pscustomobject]@{path="/api";status=$api.status;body_prefix=$api.body;error=$api.error}
if(($api.status -in @(400,405)) -and ($api.body -match 'Unsupported method|"fail"')){
  $rpi.backend_fingerprint="rpi_api_fingerprint_detected"
  $status=Invoke-ReadOnlyHttpGet "http://$($env:PS4_IP):12800/api/status"
  $rpi.observations+= [pscustomobject]@{path="/api/status";status=$status.status;body_prefix=$status.body;error=$status.error}
  if($status.status -eq 200 -and $status.body -match '"busy"\s*:'){$rpi.api_status="json_status_endpoint_detected"}
  $identity=Invoke-ReadOnlyHttpGet "http://$($env:PS4_IP):12800/api/v2/system"
  $rpi.observations+= [pscustomobject]@{path="/api/v2/system";status=$identity.status;body_prefix=$identity.body;error=$identity.error}
  if($identity.status -eq 200 -and $identity.body -match '"name"\s*:'){$rpi.api_identity="v2_identity_response_detected"}
}
$report=[ordered]@{
  schema="nr.ps4.control-plane-preflight.v3";timestamp_utc=[DateTime]::UtcNow.ToString("o")
  preflight_run_id=$env:GITHUB_RUN_ID
  runner=$env:COMPUTERNAME;runner_identity="demolidorreddragons-NR.PS4-WINDOWS-BRIDGE"
  build_run_id=$env:BUILD_RUN_ID;build_commit=$env:BUILD_HEAD_SHA;build_branch=$env:BUILD_BRANCH;collector_ref=$env:COLLECTOR_REF;collector_commit=$env:COLLECTOR_COMMIT
  target=[ordered]@{ps4_ip_source="repository_actions_variable";firmware_reported="14.02";firmware_evidence="user_reported";goldhen_reported="2.4b18.14";goldhen_distribution="GamerHack host; patnawa mirror";payload_sha256_published_by_distribution="c5480587d99efc2e3cc132352d9b7cf052dd3068280f1686e7fbb37d57e9ba8b";installed_payload_hash="not_read_from_device"}
  ftp_operations="LIST_GETSIZE_GET_ONLY";ftp_evidence=$evidence;goldhen_config_snapshot=$goldhenConfigSnapshot;remote_package_installer=$rpi
  binloader_9090_probed=$false;remote_files_modified=$false;pkg_installed=$false;prx_activated=$false;goldhen_restarted=$false
  scope="read_only_discovery_and_identity_snapshot"
}
$json=$report|ConvertTo-Json -Depth 10
$reportPath=Join-Path $root "control-plane-preflight.json"
[System.IO.File]::WriteAllText($reportPath,$json,[System.Text.UTF8Encoding]::new($false))
$json|Set-Content -LiteralPath $env:GITHUB_STEP_SUMMARY -Encoding UTF8
Write-Host $json
Get-ChildItem -LiteralPath $root -File|ForEach-Object {$hash=(Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash.ToLowerInvariant();Write-Host ("LOCAL_EVIDENCE file={0} bytes={1} sha256={2}" -f $_.Name,$_.Length,$hash)}
Write-Host "CONTROL_PLANE_READ_ONLY_COMPLETE"