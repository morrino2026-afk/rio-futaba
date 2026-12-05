param([string]$scanArgs = 'MoleMole 2', [int]$waitSec = 120)
$dir = 'C:\Project\unicore\tools'
$out = Join-Path $dir 'scan-out.txt'
Remove-Item $out -ErrorAction SilentlyContinue
$cmd = "& '$dir\kscan.exe' $scanArgs *> '$out'"
Start-Process -FilePath powershell.exe -Verb RunAs -WindowStyle Hidden -ArgumentList @(
  '-NoProfile', '-ExecutionPolicy', 'Bypass', '-Command', $cmd
)
$deadline = (Get-Date).AddSeconds($waitSec)
while ((Get-Date) -lt $deadline) {
  if (Test-Path $out) {
    $c = Get-Content $out -ErrorAction SilentlyContinue
    if ($c -and ($c | Select-String -SimpleMatch 'scanned' -Quiet)) { break }
  }
  Start-Sleep -Seconds 2
}
if (Test-Path $out) { Get-Content $out } else { 'no output' }
