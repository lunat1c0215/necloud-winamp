param(
  [string]$HostName = "127.0.0.1",
  [int]$Port = 8787,
  [int]$MaxConnections = 16
)

$ErrorActionPreference = "Stop"
function Invoke-RawStatus {
  $client = [System.Net.Sockets.TcpClient]::new()
  try {
    $client.Connect($HostName, $Port)
    $stream = $client.GetStream()
    $request = [Text.Encoding]::ASCII.GetBytes(
      "GET /status HTTP/1.1`r`nHost: $HostName`r`nConnection: close`r`n`r`n")
    $stream.Write($request, 0, $request.Length)
    $buffer = [byte[]]::new(4096)
    $text = [Text.StringBuilder]::new()
    while ($true) {
      try {
        $read = $stream.Read($buffer, 0, $buffer.Length)
      } catch {
        break
      }
      if ($read -le 0) { break }
      [void]$text.Append([Text.Encoding]::UTF8.GetString($buffer, 0, $read))
    }
    return $text.ToString()
  } finally {
    $client.Dispose()
  }
}

$idle = @()
try {
  for ($i = 0; $i -lt $MaxConnections; $i++) {
    $client = [System.Net.Sockets.TcpClient]::new()
    $client.Connect($HostName, $Port)
    $idle += $client
  }
  Start-Sleep -Milliseconds 500
  $limited = Invoke-RawStatus
  $limitedStatus = if ($limited -match '^HTTP/\d\.\d\s+(\d+)') { [int]$Matches[1] } else { 0 }
} finally {
  foreach ($client in $idle) { $client.Dispose() }
}

Start-Sleep -Seconds 2
$normal = Invoke-RawStatus
$normalStatus = if ($normal -match '^HTTP/\d\.\d\s+(\d+)') { [int]$Matches[1] } else { 0 }

[pscustomobject]@{
  idle_connections = $MaxConnections
  limited_status = $limitedStatus
  normal_status = $normalStatus
  limited_was_503 = $limitedStatus -eq 503
  recovered_to_200 = $normalStatus -eq 200
} | ConvertTo-Json
if ($limitedStatus -ne 503 -or $normalStatus -ne 200) { exit 1 }
