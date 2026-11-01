param(
  [string]$BaseUrl = "http://127.0.0.1:8787",
  [int]$Songs = 20,
  [int]$Replay = 5,
  [string]$OutputPath = ""
)

$ErrorActionPreference = "Stop"
if (-not $OutputPath) {
  $OutputPath = Join-Path (Split-Path -Parent $PSScriptRoot) ("out\url-cache-{0}.json" -f (Get-Date -Format "yyyyMMdd-HHmmss"))
}

function Get-Status {
  $text = (Invoke-WebRequest -Uri "$BaseUrl/status" -UseBasicParsing -TimeoutSec 10).Content
  return $text | ConvertFrom-Json
}

function Invoke-Head([long]$id) {
  try {
    $response = Invoke-WebRequest -Uri "$BaseUrl/s/$id.mp3" -Method Head -UseBasicParsing -TimeoutSec 30
    return [int]$response.StatusCode
  } catch {
    if ($_.Exception.Response) { return [int]$_.Exception.Response.StatusCode }
    return -1
  }
}

$before = Get-Status

$tracksText = (Invoke-WebRequest -Uri "$BaseUrl/api/tracks?liked=1" -UseBasicParsing -TimeoutSec 30).Content
$tracks = ($tracksText | ConvertFrom-Json).tracks
if (-not $tracks -or $tracks.Count -eq 0) {
  throw "no tracks returned by /api/tracks?liked=1"
}

$ids = @($tracks | Select-Object -First $Songs | ForEach-Object { [long]$_.id })
$played = @()
foreach ($id in $ids) {
  $code = Invoke-Head $id
  $played += [pscustomobject]@{ id = $id; status = $code }
}

$mid = Get-Status

$replayIds = @($played | Where-Object { $_.status -eq 200 -or $_.status -eq 206 } |
  Select-Object -First $Replay | ForEach-Object { $_.id })
$replayed = @()
foreach ($id in $replayIds) {
  $code = Invoke-Head $id
  $replayed += [pscustomobject]@{ id = $id; status = $code }
}

$after = Get-Status

$firstPassMisses = $mid.resolveMisses - $before.resolveMisses
$firstPassHits = $mid.resolveHits - $before.resolveHits
$replayMisses = $after.resolveMisses - $mid.resolveMisses
$replayHits = $after.resolveHits - $mid.resolveHits
$replayTotal = $replayHits + $replayMisses
$replayRate = if ($replayTotal -gt 0) { [double]$replayHits / $replayTotal } else { 0.0 }

$report = [ordered]@{
  base_url = $BaseUrl
  songs_requested = $ids.Count
  songs_ok = @($played | Where-Object { $_.status -eq 200 -or $_.status -eq 206 }).Count
  first_pass_hits = $firstPassHits
  first_pass_misses = $firstPassMisses
  replayed = $replayed.Count
  replay_hits = $replayHits
  replay_misses = $replayMisses
  replay_hit_rate = [math]::Round($replayRate, 4)
  entries = $after.resolveEntries
  overall_hit_rate = if (($after.resolveHits + $after.resolveMisses) -gt 0) {
    [math]::Round([double]$after.resolveHits / ($after.resolveHits + $after.resolveMisses), 4)
  } else { 0 }
  played = $played
  replayed_detail = $replayed
}
$report | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath $OutputPath -Encoding UTF8

Write-Output ("first_pass hits=$firstPassHits misses=$firstPassMisses")
Write-Output ("replay hits=$replayHits misses=$replayMisses rate=$([math]::Round($replayRate * 100, 1))%")
Write-Output ("entries=$($after.resolveEntries) report=$OutputPath")

$failed = $false
if ($replayed.Count -lt [math]::Min($Replay, 3)) {
  Write-Output "FAIL: not enough playable songs to measure replay hits"
  $failed = $true
}
if ($replayRate -lt 0.9) {
  Write-Output "FAIL: replay hit rate below 90%"
  $failed = $true
}
if ($replayMisses -gt 0) {
  Write-Output "FAIL: replay produced cache misses"
  $failed = $true
}

if ($failed) { exit 1 }
Write-Output "URL_CACHE_TEST_OK"
