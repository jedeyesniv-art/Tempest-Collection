# T3K save-state continuity check (2026-12-01): a scripted run plain vs with save at -Save and load at -Load; the end
# RAM must match (MATCH). E.g. -Save 4500 -Load 5000 -Limit 3000; -Limit 0 -Extra --logic-hz=24 for the 24 Hz mode. Output: logs\st120.
# Keep the high-score keeper out of it for 24 Hz runs (--set=keep_high_scores=0: a load restores the saved table).
param([int]$Save = 4500, [int]$Load = 5000, [int]$Limit = 3000, [string]$Level = '5', [string]$Scenario = '--check-combat', [string]$Pattern = '', [string[]]$Extra = @())
Set-Location c:\Tempest2k
$env:TEMPEST_CHECK_LEVEL = $Level
if ($Pattern) { $env:TEMPEST_CHECK_PATTERN = $Pattern } else { Remove-Item Env:TEMPEST_CHECK_PATTERN -ErrorAction SilentlyContinue }
$results = @{}
foreach ($mode in 'plain', 'saveload') {
  $ud = "logs\st120\ud_$mode"; Remove-Item -Recurse -Force $ud -ErrorAction SilentlyContinue
  $a = @($Scenario, "--userdata=$ud") + $Extra; if ($Limit -gt 0) { $a += "--fine-check-limit=$Limit" }
  if ($mode -eq 'saveload') { $a += @("--statetest=$($Save):save", "--statetest=$($Load):load") }
  $p = Start-Process build\t3k.exe -ArgumentList $a -RedirectStandardOutput "logs\st120\$mode.out" -RedirectStandardError "logs\st120\$mode.err" -PassThru
  if (-not $p.WaitForExit(400000)) { $p.Kill(); "$mode TIMEOUT" }
  $results[$mode] = (Get-Content "logs\st120\$mode.out" | Select-String 'final memory').Line
  Get-Content "logs\st120\$mode.err" | Select-String 'Native state saved|resumed|Native runtime|Cannot' | ForEach-Object { "  [$mode] $($_.Line)" }
}
"plain:    $($results['plain'])"
"saveload: $($results['saveload'])"
$a = ($results['plain'] -split ' ')[3]; $b = ($results['saveload'] -split ' ')[3]
if ($a -and $a -eq $b) { 'MATCH' } else { 'DIFFERENT' }
