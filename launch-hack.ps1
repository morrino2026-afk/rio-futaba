$dir = 'C:\Project\gi-cheat-main\run'
Start-Process -FilePath (Join-Path $dir 'hack.exe') -WorkingDirectory $dir -Verb RunAs
Start-Sleep -Seconds 12
Get-Process -Name hack -ErrorAction SilentlyContinue | Select-Object Id, StartTime
if (Test-Path (Join-Path $dir 'hack.log')) {
  Get-Content (Join-Path $dir 'hack.log')
} else {
  'no log'
}
