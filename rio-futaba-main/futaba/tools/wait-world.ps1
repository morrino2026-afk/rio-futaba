$dir = 'C:\Project\unicore\tools'
$out = Join-Path $dir 'ginspect-wait.txt'
Remove-Item $out -ErrorAction SilentlyContinue
for ($i = 0; $i -lt 24; $i++) {
  & "$dir\ginspect.exe" *>&1 | Out-File -FilePath $out -Encoding utf8
  $text = Get-Content $out -Raw -ErrorAction SilentlyContinue
  if ($text -and $text -match 'EntityManager \[statics\+0xA2E0\] = 0x[1-9A-Fa-f]') { break }
  Start-Sleep -Seconds 5
}
Get-Content $out -ErrorAction SilentlyContinue
