param(
  [string]$WorkDir = ""
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$build = Join-Path $root "src\necloud\tests\build_cache_limit_test.bat"
$exe = Join-Path $root "src\necloud\tests\cache_limit_test.exe"

& cmd /c $build
if ($LASTEXITCODE -ne 0) {
  throw "cache_limit_test build failed (exit $LASTEXITCODE)"
}

$owned = $false
if (-not $WorkDir) {
  $WorkDir = Join-Path $env:TEMP ("necloud-cache-limit-" + [guid]::NewGuid().ToString("N").Substring(0, 8))
  $owned = $true
}

& $exe $WorkDir
$code = $LASTEXITCODE

if ($owned -and (Test-Path -LiteralPath $WorkDir)) {
  Remove-Item -LiteralPath $WorkDir -Recurse -Force -ErrorAction SilentlyContinue
}

if ($code -ne 0) {
  throw "cache limit test failed (exit $code)"
}
Write-Output "CACHE_LIMIT_TEST_OK"
