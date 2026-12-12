$root = $PSScriptRoot
$dir = Join-Path $root 'run'
$exe = Join-Path $dir 'futaba.exe'
$log = Join-Path $dir 'futaba.log'

Get-Process -Name futaba -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep -Milliseconds 500
Remove-Item $log -ErrorAction SilentlyContinue

$p = Start-Process -FilePath $exe -WorkingDirectory $dir -Verb RunAs -PassThru
Start-Sleep -Seconds 10

$running = Get-Process -Id $p.Id -ErrorAction SilentlyContinue
"FUTABA running after 10s: $([bool]$running)"
if (Test-Path $log) { Get-Content $log } else { 'no log' }
