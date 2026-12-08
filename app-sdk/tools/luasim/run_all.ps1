# Runs the simulator's built-in tests and the lua-2048 sample on both boards.
# usage: powershell -File app-sdk/tools/luasim/run_all.ps1 <out dir>
param([Parameter(Mandatory = $true)][string]$Out)
$ErrorActionPreference = 'Continue'
$env:PYTHONIOENCODING = 'utf-8'
$root = Resolve-Path "$PSScriptRoot\..\..\.."
Set-Location $root
New-Item -ItemType Directory -Force $Out | Out-Null
$runs = @(
  @('app-sdk/tools/luasim/tests/selftest', 'app-sdk/tools/luasim/tests/selftest/script.txt', 'selftest', 0),
  @('app-sdk/tools/luasim/tests/limits', 'app-sdk/tools/luasim/tests/limits/script.txt', 'limits', 1),
  @('app-sdk/tools/luasim/tests/storeio', 'app-sdk/tools/luasim/tests/storeio/script.txt', 'storeio', 0),
  @('app-sdk/tools/luasim/tests/bench', 'app-sdk/tools/luasim/tests/bench/script.txt', 'bench', 0),
  @('app-sdk/tools/luasim/tests/gesture', 'app-sdk/tools/luasim/tests/gesture/script.txt', 'gesture', 0),
  @('app-sdk/apps/lua-keys', 'app-sdk/apps/lua-keys/sim/keys.txt', 'lua-keys', 0),
  @('app-sdk/apps/lua-2048', 'app-sdk/apps/lua-2048/sim/play.txt', 'lua-2048', 0))
$bad = 0
foreach ($r in $runs) {
  & python app-sdk/tools/luasim/luasim.py $r[0] $r[1] (Join-Path $Out $r[2]) *> (Join-Path $Out "$($r[2]).console.txt")
  $rc = $LASTEXITCODE
  $ok = $rc -eq $r[3]
  if (-not $ok) { $bad++ }
  "{0,-10} rc={1} expected={2} {3}" -f $r[2], $rc, $r[3], $(if ($ok) { 'OK' } else { 'UNEXPECTED' })
}
foreach ($b in 's3', 'plus') {
  $pass = (Select-String -Path (Join-Path $Out "selftest\$b\log.txt") -Pattern 'PASS ' -Encoding UTF8).Count
  $fail = (Select-String -Path (Join-Path $Out "selftest\$b\log.txt") -Pattern 'FAIL ' -Encoding UTF8).Count
  $err = (Select-String -Path (Join-Path $Out "limits\$b\log.txt") -Pattern '  ERROR' -Encoding UTF8).Count
  "selftest $b : $pass PASS, $fail FAIL; limits $b : $err ERROR lines (3 expected)"
  $gp = (Select-String -Path (Join-Path $Out "gesture\$b\log.txt") -Pattern 'PASS ' -Encoding UTF8).Count
  $gb = (Select-String -Path (Join-Path $Out "gesture\$b\log.txt") -Pattern 'system back' -Encoding UTF8).Count
  "gesture $b : $gp PASS (1 expected), $gb system back (1 expected)"
  if ($pass -eq 0 -or $fail -ne 0 -or $err -ne 3 -or $gp -ne 1 -or $gb -ne 1) { $bad++ }
}
exit $bad
