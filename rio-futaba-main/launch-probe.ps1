Start-Process -FilePath powershell.exe -Verb RunAs -WindowStyle Hidden -ArgumentList @(
  '-NoProfile',
  '-ExecutionPolicy',
  'Bypass',
  '-File',
  'C:\Project\probe-elev.ps1'
)
Start-Sleep -Seconds 8
if (Test-Path C:\Project\elev-test.txt) {
  Get-Content C:\Project\elev-test.txt
} else {
  'no output - elevation may have been denied'
}
