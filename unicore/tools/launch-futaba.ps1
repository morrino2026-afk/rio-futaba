$dir = 'C:\Project\unicore\run'
Get-Process -Name futaba -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep -Milliseconds 500
Remove-Item (Join-Path $dir 'futaba.log') -ErrorAction SilentlyContinue
$p = Start-Process -FilePath (Join-Path $dir 'futaba.exe') -WorkingDirectory $dir -Verb RunAs -PassThru
Start-Sleep -Seconds 10
$running = Get-Process -Id $p.Id -ErrorAction SilentlyContinue
"unicore running after 10s: $([bool]$running)"
if (Test-Path (Join-Path $dir 'futaba.log')) { Get-Content (Join-Path $dir 'futaba.log') } else { 'no log' }
