param(
  [string]$BaseUrl = "http://127.0.0.1:8787",
  [long[]]$SongIds = @(27856088, 25676872, 402561105, 28959007, 2692293890),
  [int]$Workers = 32,
  [int]$RequestsPerWorker = 200,
  [int]$DurationSeconds = 600,
  [int]$SampleSeconds = 10,
  [string]$OutputPath = ""
)

$ErrorActionPreference = "Stop"
if (-not $OutputPath) {
  $OutputPath = Join-Path $PSScriptRoot ("stress-http-{0}.json" -f (Get-Date -Format "yyyyMMdd-HHmmss"))
}

$proc = Get-Process winamp -ErrorAction Stop
$baseline = [ordered]@{
  pid = $proc.Id
  threads = $proc.Threads.Count
  handles = $proc.HandleCount
  working_set = $proc.WorkingSet64
}

$jobScript = {
  param($BaseUrl, $SongIds, $RequestsPerWorker, $DurationSeconds, $EventName)
  $start_event = [Threading.EventWaitHandle]::OpenExisting($EventName)
  try {
    if (-not $start_event.WaitOne(30000)) { throw "stress start barrier timeout" }
  } finally {
    $start_event.Dispose()
  }
  $handler = [System.Net.Http.HttpClientHandler]::new()
  $handler.UseProxy = $false
  $client = [System.Net.Http.HttpClient]::new($handler)
  $client.Timeout = [TimeSpan]::FromSeconds(20)
  $random = [System.Random]::new([Environment]::TickCount -bor $PID)
  $codes = @{}
  $errors = 0
  $bytes = 0L
  $started = [Diagnostics.Stopwatch]::StartNew()
  for ($i = 0; $i -lt $RequestsPerWorker; $i++) {
    $target = [TimeSpan]::FromSeconds(($DurationSeconds * $i) / [Math]::Max(1, $RequestsPerWorker - 1))
    $wait = $target.TotalMilliseconds - $started.Elapsed.TotalMilliseconds
    if ($wait -gt 0) { Start-Sleep -Milliseconds ([int]$wait) }
    if ($started.Elapsed.TotalSeconds -ge $DurationSeconds) { break }
    $id = $SongIds[$random.Next($SongIds.Count)]
    $first = $random.Next(0, 1048576)
    $last = $first + $random.Next(16384, 131072) - 1
    $request = [System.Net.Http.HttpRequestMessage]::new(
      [System.Net.Http.HttpMethod]::Get, "$BaseUrl/s/$id.mp3")
    $request.Headers.Range = [System.Net.Http.Headers.RangeHeaderValue]::new($first, $last)
    try {
      $response = $client.SendAsync(
        $request, [System.Net.Http.HttpCompletionOption]::ResponseContentRead).GetAwaiter().GetResult()
      $code = [int]$response.StatusCode
      if (-not $codes.ContainsKey($code)) { $codes[$code] = 0 }
      $codes[$code]++
      if ($response.Content) {
        $body = $response.Content.ReadAsByteArrayAsync().GetAwaiter().GetResult()
        $bytes += $body.Length
      }
      $response.Dispose()
    } catch {
      $errors++
    } finally {
      $request.Dispose()
    }
  }
  $client.Dispose()
  [pscustomobject]@{
    codes = $codes
    errors = $errors
    bytes = $bytes
    elapsed_s = [Math]::Round($started.Elapsed.TotalSeconds, 1)
  }
}

$jobs = @()
$eventName = "Local\NECloudStressStart-$PID"
$startEvent = [Threading.EventWaitHandle]::new(
  $false, [Threading.EventResetMode]::ManualReset, $eventName)
for ($i = 0; $i -lt $Workers; $i++) {
  $jobs += Start-ThreadJob -ThrottleLimit $Workers -ScriptBlock $jobScript -ArgumentList @(
    $BaseUrl, $SongIds, $RequestsPerWorker, $DurationSeconds, $eventName)
}
$readyDeadline = (Get-Date).AddSeconds(45)
while (($jobs | Where-Object State -ne "Running").Count -gt 0) {
  if ((Get-Date) -ge $readyDeadline) { throw "thread jobs did not start" }
  Start-Sleep -Milliseconds 100
}
Start-Sleep -Seconds 1
$startEvent.Set() | Out-Null
$startEvent.Dispose()

$samples = @()
$overall = [Diagnostics.Stopwatch]::StartNew()
while (($jobs | Where-Object State -in @("Running", "NotStarted")).Count -gt 0) {
  $p = Get-Process -Id $baseline.pid -ErrorAction Stop
  $samples += [pscustomobject]@{
    t = [Math]::Round($overall.Elapsed.TotalSeconds, 1)
    threads = $p.Threads.Count
    handles = $p.HandleCount
    working_set = $p.WorkingSet64
    responding = $p.Responding
  }
  Start-Sleep -Seconds $SampleSeconds
}

$results = @($jobs | Receive-Job -Wait -AutoRemoveJob)
$codes = @{}
$errors = 0
$bytes = 0L
foreach ($result in $results) {
  $errors += $result.errors
  $bytes += $result.bytes
  foreach ($key in $result.codes.Keys) {
    if (-not $codes.ContainsKey($key)) { $codes[$key] = 0 }
    $codes[$key] += $result.codes[$key]
  }
}

$threadValues = @($samples | ForEach-Object threads)
$handleValues = @($samples | ForEach-Object handles)
$final = Get-Process -Id $baseline.pid
$statusCodes = [ordered]@{}
foreach ($key in ($codes.Keys | Sort-Object)) {
  $statusCodes["$key"] = $codes[$key]
}
$report = [pscustomobject]@{
  started = (Get-Date).ToString("o")
  base_url = $BaseUrl
  workers = $Workers
  requests_per_worker = $RequestsPerWorker
  duration_seconds = $DurationSeconds
  elapsed_seconds = [Math]::Round($overall.Elapsed.TotalSeconds, 1)
  status_codes = $statusCodes
  network_errors = $errors
  response_bytes = $bytes
  baseline = $baseline
  samples = $samples
  final = [pscustomobject]@{
    threads = $final.Threads.Count
    handles = $final.HandleCount
    working_set = $final.WorkingSet64
    responding = $final.Responding
  }
  thread_min = ($threadValues | Measure-Object -Minimum).Minimum
  thread_max = ($threadValues | Measure-Object -Maximum).Maximum
  handle_min = ($handleValues | Measure-Object -Minimum).Minimum
  handle_max = ($handleValues | Measure-Object -Maximum).Maximum
  process_alive = -not $final.HasExited
}
$report | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath $OutputPath -Encoding utf8
$report | ConvertTo-Json -Depth 8
Write-Host "REPORT=$OutputPath"
