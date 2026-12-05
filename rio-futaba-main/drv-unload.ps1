$key = 'HKLM:\SYSTEM\CurrentControlSet\Services\GxKmd2'
$sys = 'C:\Project\gi-cheat-main\run\driver\kmem.sys'
$out = 'C:\Project\drv-unload.txt'
$lines = @()
Get-Process -Name hack -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep -Milliseconds 800
New-Item -Path $key -Force | Out-Null
New-ItemProperty -Path $key -Name ImagePath -PropertyType ExpandString -Value ('\??\' + $sys) -Force | Out-Null
New-ItemProperty -Path $key -Name Type -PropertyType DWord -Value 1 -Force | Out-Null
New-ItemProperty -Path $key -Name Start -PropertyType DWord -Value 3 -Force | Out-Null
New-ItemProperty -Path $key -Name ErrorControl -PropertyType DWord -Value 0 -Force | Out-Null
$lines += (& 'C:\Project\gi-cheat-main\tools\drvctl.exe' unload 2>&1)
$h = [IO.File]::Open('\\.\GLOBALROOT\Device\GxKmd2', 'Open', 'ReadWrite', 'None')
if ($h) { $lines += 'device still open'; $h.Close() } else { $lines += 'device closed' }
$lines | Out-File -Encoding ascii $out
