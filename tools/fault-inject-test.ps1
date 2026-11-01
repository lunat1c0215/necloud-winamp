param(
  [string]$Root = "E:\Documents\ChatGPT\winamp",
  [long]$SongId = 27856088
)

$ErrorActionPreference = "Stop"
$logPath = Join-Path $env:APPDATA "Winamp\necloud.log"
$plugins = Join-Path $Root "Winamp\Plugins"

function Stop-Winamp {
  $p = Get-Process winamp -ErrorAction SilentlyContinue
  if ($p) {
    $p.CloseMainWindow() | Out-Null
    if (-not $p.WaitForExit(15000)) {
      throw "Winamp did not exit within 15s"
    }
  }
}

function Start-Winamp {
  Start-Process -FilePath (Join-Path $Root "Winamp\winamp.exe") `
    -WorkingDirectory (Join-Path $Root "Winamp")
  $deadline = (Get-Date).AddSeconds(25)
  while ((Get-Date) -lt $deadline) {
    try {
      $r = Invoke-WebRequest -UseBasicParsing "http://127.0.0.1:8787/status" -TimeoutSec 2
      if ($r.StatusCode -eq 200) { return }
    } catch {}
    Start-Sleep -Milliseconds 300
  }
  throw "Winamp/server did not become ready"
}

function Build-Pair([string]$defines) {
  $env:NECLOUD_EXTRA_DEFINES = $defines
  cmd /c "`"$Root\src\necloud\build.bat`""
  if ($LASTEXITCODE -ne 0) { throw "gen_necloud build failed" }
  cmd /c "`"$Root\src\ml_necloud\build.bat`""
  if ($LASTEXITCODE -ne 0) { throw "ml_necloud build failed" }
}

function Install-Pair {
  Copy-Item -LiteralPath (Join-Path $Root "src\necloud\gen_necloud.dll") `
    -Destination (Join-Path $plugins "gen_necloud.dll") -Force
  Copy-Item -LiteralPath (Join-Path $Root "src\ml_necloud\ml_necloud.dll") `
    -Destination (Join-Path $plugins "ml_necloud.dll") -Force
}

function Read-LogSince([long]$offset) {
  if (-not (Test-Path -LiteralPath $logPath)) { return "" }
  $stream = [IO.File]::Open($logPath, [IO.FileMode]::Open,
    [IO.FileAccess]::Read, [IO.FileShare]::ReadWrite)
  try {
    if ($offset -gt $stream.Length) { $offset = 0 }
    $stream.Seek($offset, [IO.SeekOrigin]::Begin) | Out-Null
    $reader = [IO.StreamReader]::new($stream, [Text.Encoding]::UTF8)
    try { return $reader.ReadToEnd() } finally { $reader.Dispose() }
  } finally {
    $stream.Dispose()
  }
}

function Wait-LogPattern([long]$offset, [string]$pattern, [int]$seconds) {
  $deadline = (Get-Date).AddSeconds($seconds)
  do {
    $text = Read-LogSince $offset
    if ($text -match $pattern) { return $text }
    Start-Sleep -Milliseconds 300
  } while ((Get-Date) -lt $deadline)
  return (Read-LogSince $offset)
}

$offset = if (Test-Path -LiteralPath $logPath) { (Get-Item $logPath).Length } else { 0 }
$result = [ordered]@{
  ui_fault_logged = $false
  http_fault_logged = $false
  request_failed_as_expected = $false
  http_response_bytes = -1
  winamp_alive = $false
  winamp_responding = $false
  restored_clean_build = $false
}

try {
  Stop-Winamp
  Build-Pair "/DNECLOUD_FAULT_INJECT"
  Install-Pair
  Start-Winamp

  $log = Wait-LogPattern $offset "injected FillView fault" 15
  $result.ui_fault_logged = $log -match "\[fault\] ui wndproc.*injected FillView fault"

  try {
    $tcp = [System.Net.Sockets.TcpClient]::new()
    try {
      $tcp.Connect("127.0.0.1", 8787)
      $stream = $tcp.GetStream()
      $request = [Text.Encoding]::ASCII.GetBytes(
        "GET /s/$SongId.mp3 HTTP/1.1`r`nHost: 127.0.0.1`r`nRange: bytes=0-4095`r`nConnection: close`r`n`r`n")
      $stream.Write($request, 0, $request.Length)
      $buffer = [byte[]]::new(4096)
      $total = 0
      while ($true) {
        try { $read = $stream.Read($buffer, 0, $buffer.Length) } catch { break }
        if ($read -le 0) { break }
        $total += $read
      }
      $result.http_response_bytes = $total
      $result.request_failed_as_expected = $total -eq 0
    } finally {
      $tcp.Dispose()
    }
  } catch {
    $result.request_failed_as_expected = $true
  }

  $log = Wait-LogPattern $offset "injected ServeSong fault" 10
  $result.http_fault_logged = $log -match "\[fault\] client handler: injected ServeSong fault"
  $p = Get-Process winamp -ErrorAction SilentlyContinue
  $result.winamp_alive = [bool]$p
  $result.winamp_responding = [bool]($p -and $p.Responding)
} finally {
  Stop-Winamp
  Build-Pair ""
  Install-Pair
  Start-Winamp
  $result.restored_clean_build = $true
}

$result | ConvertTo-Json
if (-not ($result.ui_fault_logged -and $result.http_fault_logged -and
          $result.winamp_alive -and $result.winamp_responding -and
          $result.restored_clean_build)) {
  exit 1
}
