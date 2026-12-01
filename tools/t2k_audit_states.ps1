# T2K renderer audit runs (2026-12-01): RM_AUDIT over every T2K state + boot attract + bonus wins.
$ErrorActionPreference = 'Stop'
Set-Location c:\Tempest2k
$out = 'logs\audit\runs'
New-Item -ItemType Directory -Force $out | Out-Null
$jag = '"Tempest 2000 (1994).jag"'
$pokes = @('--poke=1:805BCA:4E71','--poke=1:805BCC:4E71','--poke=1:805BE4:4E71','--poke=1:805BE6:4E71')
$runs = [ordered]@{}
$runs['boot'] = @('--frames=40000')
foreach ($st in Get-ChildItem logs -Recurse -Filter *.state) {
  $rel = $st.FullName.Substring((Get-Location).Path.Length + 1)
  if ($rel -match 't3k|t81|claw|playcheck|audit') { continue }
  $name = ($rel -replace '[\\/]', '_') -replace '\.state$', ''
  $runs[$name] = @('--frames=3000', "--state=$($rel -replace '\\','/')")
}
$runs['m7win_slot1'] = @('--frames=3000', '--state=logs/m7bug/slot1.state') + $pokes
$runs['m7win_preend'] = @('--frames=3000', '--state=logs/m7bug/pre_end.state') + $pokes
$i = 0
foreach ($k in $runs.Keys) {
  $i++
  $env:RM_AUDIT = "$out\$k.txt"
  $args = @($jag, '--headless', "--userdata=logs/audit/ud_$k") + $runs[$k]
  $t = [Diagnostics.Stopwatch]::StartNew()
  $p = Start-Process build\t2k.exe -ArgumentList $args -PassThru -RedirectStandardError "$out\$k.err"
  if (-not $p.WaitForExit(180000)) { $p.Kill(); $note = 'TIMEOUT' } else { $note = "exit $($p.ExitCode)" }
  "[{0}/{1}] {2,-28} {3,-10} {4:n1} s" -f $i, $runs.Count, $k, $note, $t.Elapsed.TotalSeconds
}
$env:RM_AUDIT = $null
