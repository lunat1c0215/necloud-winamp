param(
  [string]$WinampDir = (Join-Path $PSScriptRoot '..\Winamp'),
  [switch]$NoRestart
)

$ErrorActionPreference = 'Stop'

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$winampRoot = (Resolve-Path $WinampDir).Path
$pluginDir = Join-Path $winampRoot 'Plugins'
$winampExe = Join-Path $winampRoot 'winamp.exe'

$deployments = @(
  @{
    Name = 'gen_necloud.dll'
    Source = Join-Path $repoRoot 'src\necloud\gen_necloud.dll'
    Target = Join-Path $pluginDir 'gen_necloud.dll'
  },
  @{
    Name = 'ml_necloud.dll'
    Source = Join-Path $repoRoot 'src\ml_necloud\ml_necloud.dll'
    Target = Join-Path $pluginDir 'ml_necloud.dll'
  }
)

if (-not (Test-Path -LiteralPath $winampExe -PathType Leaf)) {
  throw "Winamp executable not found: $winampExe"
}
if (-not (Test-Path -LiteralPath $pluginDir -PathType Container)) {
  throw "Winamp Plugins directory not found: $pluginDir"
}
foreach ($item in $deployments) {
  if (-not (Test-Path -LiteralPath $item.Source -PathType Leaf)) {
    throw "Build output not found: $($item.Source)"
  }
  if (-not (Test-Path -LiteralPath $item.Target -PathType Leaf)) {
    throw "Existing plugin not found (deployment backup requires it): $($item.Target)"
  }
}

$backupRoot = Join-Path $repoRoot ('backups\deploy-' + (Get-Date -Format 'yyyyMMdd-HHmmss-fff') + '-' + $PID)
New-Item -ItemType Directory -Path $backupRoot -Force | Out-Null
foreach ($item in $deployments) {
  Copy-Item -LiteralPath $item.Target -Destination (Join-Path $backupRoot $item.Name)
}

$exeFullPath = [IO.Path]::GetFullPath($winampExe)
$running = @(Get-Process -Name 'winamp' -ErrorAction SilentlyContinue |
  Where-Object {
    try { [IO.Path]::GetFullPath($_.Path) -ieq $exeFullPath }
    catch { $false }
  })
foreach ($process in $running) {
  if (-not $process.CloseMainWindow()) {
    throw "Winamp PID $($process.Id) did not accept a normal close request; plugins were not replaced."
  }
}
foreach ($process in $running) {
  if (-not $process.WaitForExit(15000)) {
    throw "Winamp PID $($process.Id) did not exit within 15 seconds; plugins were not replaced."
  }
}

$staged = @()
try {
  foreach ($item in $deployments) {
    $tempPath = Join-Path $pluginDir ('.' + $item.Name + '.' + $PID + '.tmp')
    Copy-Item -LiteralPath $item.Source -Destination $tempPath
    $sourceHash = (Get-FileHash -LiteralPath $item.Source -Algorithm SHA256).Hash
    $tempHash = (Get-FileHash -LiteralPath $tempPath -Algorithm SHA256).Hash
    if ($sourceHash -ne $tempHash) {
      throw "Staged hash mismatch for $($item.Name)"
    }
    $staged += @{ Item = $item; Temp = $tempPath; Hash = $sourceHash }
  }

  foreach ($entry in $staged) {
    Move-Item -LiteralPath $entry.Temp -Destination $entry.Item.Target -Force
  }
  foreach ($entry in $staged) {
    $targetHash = (Get-FileHash -LiteralPath $entry.Item.Target -Algorithm SHA256).Hash
    if ($entry.Hash -ne $targetHash) {
      throw "Deployed hash mismatch for $($entry.Item.Name)"
    }
  }
}
catch {
  foreach ($item in $deployments) {
    $backupPath = Join-Path $backupRoot $item.Name
    if (Test-Path -LiteralPath $backupPath -PathType Leaf) {
      Copy-Item -LiteralPath $backupPath -Destination $item.Target -Force
    }
  }
  throw
}
finally {
  foreach ($entry in $staged) {
    if (Test-Path -LiteralPath $entry.Temp) {
      Remove-Item -LiteralPath $entry.Temp -Force
    }
  }
}

$started = $null
if (-not $NoRestart -and $running.Count -gt 0) {
  $started = Start-Process -FilePath $winampExe -WorkingDirectory $winampRoot -PassThru
  $loaded = $false
  for ($attempt = 0; $attempt -lt 30; $attempt++) {
    Start-Sleep -Milliseconds 500
    try {
      $modules = @($started.Modules)
      $loaded = $true
      foreach ($item in $deployments) {
        $module = $modules | Where-Object { $_.ModuleName -ieq $item.Name } |
          Select-Object -First 1
        if (-not $module -or
            [IO.Path]::GetFullPath($module.FileName) -ine
              [IO.Path]::GetFullPath($item.Target)) {
          $loaded = $false
          break
        }
      }
      if ($loaded) { break }
    }
    catch {}
  }
  if (-not $loaded) {
    if ($started.CloseMainWindow() -and $started.WaitForExit(15000)) {
      foreach ($item in $deployments) {
        Copy-Item -LiteralPath (Join-Path $backupRoot $item.Name) `
          -Destination $item.Target -Force
      }
      Start-Process -FilePath $winampExe -WorkingDirectory $winampRoot | Out-Null
      throw "Plugin load verification failed; previous DLLs were restored and Winamp restarted. Backup: $backupRoot"
    }
    throw "Plugin load verification failed and Winamp did not close for automatic rollback. Backup: $backupRoot"
  }
}

$pluginResults = foreach ($item in $deployments) {
  [pscustomobject]@{
    Plugin = $item.Name
    SHA256 = (Get-FileHash -LiteralPath $item.Target -Algorithm SHA256).Hash
    Target = $item.Target
  }
}
Write-Output "Backup: $backupRoot"
if ($running.Count -eq 0) {
  Write-Output 'Winamp was not running; files were deployed without restart.'
} elseif ($NoRestart) {
  Write-Output 'Winamp was stopped for deployment and was not restarted (-NoRestart).'
} else {
  Write-Output "Winamp restarted; PID=$($started.Id)"
}
$pluginResults | Format-Table -AutoSize | Out-String | Write-Output
