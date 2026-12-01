# T2K renderer audit, scripted routes (2026-12-01): every mode played with fire, the AI droid, the game's pause.
Set-Location c:\Tempest2k
$out = 'logs\audit\runs'
$jag = '"Tempest 2000 (1994).jag"'
function Fire($from, $to) { $r = @(); for ($f = $from; $f -lt $to; $f += 6) { $r += "--press=$($f):b:3" }; $r }
$routes = [ordered]@{
  'route_trad'  = @('--state=logs/modesel.state', '--press=200:up:6', '--press=240:up:6', '--press=290:b:6', '--press=450:b:6', '--press=550:b:6') + (Fire 700 8000)
  'route_plus'  = @('--state=logs/modesel.state', '--press=200:up:6', '--press=290:b:6', '--press=470:down:6', '--press=530:b:6', '--press=700:b:6', '--press=800:b:6') + (Fire 900 8000)
  'route_duel'  = @('--state=logs/modesel.state', '--press=200:down:6', '--press=290:b:6', '--press=470:b:6', '--press=650:b:6', '--press=850:b:6', '--press=950:b:6') + (Fire 1100 8000)
  'route_pause' = @('--state=logs/play.state', '--press=300:start:4', '--press=700:start:4') + (Fire 800 8000)
}
foreach ($k in $routes.Keys) {
  $env:RM_AUDIT = "$out\$k.txt"
  $args = @($jag, '--headless', '--frames=8000', "--userdata=logs/audit/ud_$k") + $routes[$k]
  $t = [Diagnostics.Stopwatch]::StartNew()
  $p = Start-Process build\t2k.exe -ArgumentList $args -PassThru
  if (-not $p.WaitForExit(240000)) { $p.Kill(); $note = 'TIMEOUT' } else { $note = 'done' }
  "{0,-14} {1} {2:n1} s" -f $k, $note, $t.Elapsed.TotalSeconds
}
$env:RM_AUDIT = $null
