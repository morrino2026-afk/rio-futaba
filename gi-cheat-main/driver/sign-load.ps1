$ErrorActionPreference = 'Stop'
$dir = Split-Path -Parent $MyInvocation.MyCommand.Path
$pfx = Join-Path $dir 'test.pfx'
$sys = Join-Path $dir 'kmem.sys'
$pass = 'hack123'
$sec = ConvertTo-SecureString -String $pass -Force -AsPlainText

if (-not (Test-Path $sys)) { throw "missing $sys - run build.ps1 first" }

if (-not (Test-Path $pfx)) {
  $cert = New-SelfSignedCertificate -Type CodeSigningCert -Subject 'CN=hack test' -KeyUsage DigitalSignature -FriendlyName 'hack test' -CertStoreLocation Cert:\CurrentUser\My
  Export-PfxCertificate -Cert $cert -FilePath $pfx -Password $sec | Out-Null
}

$signtool = Get-ChildItem 'C:\Program Files (x86)\Windows Kits\10\bin' -Recurse -Filter signtool.exe -ErrorAction SilentlyContinue |
  Where-Object { $_.FullName -match '\\x64\\signtool.exe$' } | Sort-Object FullName -Descending |
  Select-Object -First 1 -ExpandProperty FullName
if (-not $signtool) { throw 'signtool.exe not found' }

& $signtool sign /f $pfx /p $pass /fd sha256 $sys
if ($LASTEXITCODE -ne 0) { throw "signtool failed $LASTEXITCODE" }

Import-PfxCertificate -FilePath $pfx -CertStoreLocation Cert:\LocalMachine\Root -Password $sec | Out-Null
Import-PfxCertificate -FilePath $pfx -CertStoreLocation Cert:\LocalMachine\TrustedPublisher -Password $sec | Out-Null

$boot = (bcdedit /enum '{current}' | Out-String)
if ($boot -notmatch 'testsigning\s+Yes') {
  bcdedit /set testsigning on
  Write-Output 'SIGNED. REBOOT REQUIRED (testsigning was off).'
} else {
  Write-Output 'SIGNED. testsigning already on.'
}
