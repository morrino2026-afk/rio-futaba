Remove-Item C:\Project\drv-unload.txt -ErrorAction SilentlyContinue
Start-Process -FilePath powershell.exe -Verb RunAs -WindowStyle Hidden -ArgumentList @(
  '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', 'C:\Project\drv-unload.ps1'
)
Start-Sleep -Seconds 8
if (Test-Path C:\Project\drv-unload.txt) { Get-Content C:\Project\drv-unload.txt } else { 'no output' }
