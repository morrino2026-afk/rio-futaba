$dir = 'C:\Project\gi-cheat-main\run'
$p = Start-Process -FilePath (Join-Path $dir 'hack.exe') -WorkingDirectory $dir -Verb RunAs -PassThru
Start-Sleep -Seconds 6
$alive1 = Get-Process -Id $p.Id -ErrorAction SilentlyContinue
"after 6s alive: $([bool]$alive1)"
Start-Sleep -Seconds 24
$alive2 = Get-Process -Id $p.Id -ErrorAction SilentlyContinue
"after 30s alive: $([bool]$alive2)"
Get-Content (Join-Path $dir 'hack.log') -ErrorAction SilentlyContinue
