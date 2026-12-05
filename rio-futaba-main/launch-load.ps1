$dir = 'C:\Project\gi-cheat-main\run'
Get-Process -Name hack -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep -Milliseconds 500
Copy-Item 'C:\Project\gi-cheat-main\build2\hack.exe' (Join-Path $dir 'hack.exe') -Force
Copy-Item 'C:\Project\gi-cheat-main\driver\kmem.sys' (Join-Path $dir 'driver\kmem.sys') -Force
Remove-Item (Join-Path $dir 'hack.log') -ErrorAction SilentlyContinue
$p = Start-Process -FilePath (Join-Path $dir 'hack.exe') -WorkingDirectory $dir -Verb RunAs -PassThru
Start-Sleep -Seconds 10
$running = Get-Process -Id $p.Id -ErrorAction SilentlyContinue
"hack running after 10s: $([bool]$running)"
if (Test-Path (Join-Path $dir 'hack.log')) { Get-Content (Join-Path $dir 'hack.log') } else { 'no log' }
