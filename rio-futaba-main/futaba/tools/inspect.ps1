param([string]$ginspectArgs = '', [int]$waitSec = 40)
$dir = 'C:\Project\unicore\tools'
$out = Join-Path $dir 'ginspect-out.txt'
Remove-Item $out -ErrorAction SilentlyContinue
$cmd = "& '$dir\ginspect.exe' $ginspectArgs *> '$out'"
Start-Process -FilePath powershell.exe -Verb RunAs -WindowStyle Hidden -ArgumentList @(
  '-NoProfile', '-ExecutionPolicy', 'Bypass', '-Command', $cmd
)
$deadline = (Get-Date).AddSeconds($waitSec)
while ((Get-Date) -lt $deadline) {
  if (Test-Path $out) {
    $c = Get-Content $out -ErrorAction SilentlyContinue
    $done = ($c | Select-String -SimpleMatch 'EntityManager' -Quiet)
    if (-not $done) { $done = ($c | Select-String -SimpleMatch 'not running' -Quiet) }
    if ($done) { break }
  }
  Start-Sleep -Milliseconds 500
}
if (Test-Path $out) { Get-Content $out } else { 'no output' }
