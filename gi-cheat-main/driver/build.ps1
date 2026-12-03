# build.ps1 — compile driver/kmem.sys with the installed WDK + MSVC.
# No Visual Studio project, no MSBuild: cl + link, same as the WDK samples.
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$wdk  = 'C:\Program Files (x86)\Windows Kits\10'

$ver = Get-ChildItem (Join-Path $wdk 'Include') -Directory |
       Where-Object { Test-Path (Join-Path $_.FullName 'km') } |
       Sort-Object Name -Descending | Select-Object -First 1
if (-not $ver) { throw 'No WDK kernel headers found (Include\<ver>\km).' }

$cl = Get-ChildItem 'C:\Program Files\Microsoft Visual Studio' -Recurse -Filter cl.exe -ErrorAction SilentlyContinue |
      Where-Object { $_.FullName -match 'Host[xX]64\\x64\\cl.exe' } |
      Sort-Object FullName -Descending | Select-Object -First 1
if (-not $cl) { throw 'MSVC x64 cl.exe not found.' }
$msvc = $cl.Directory.Parent.Parent.Parent.FullName

$env:INCLUDE = @(
    (Join-Path $wdk "Include\$($ver.Name)\km"),
    (Join-Path $wdk "Include\$($ver.Name)\km\crt"),
    (Join-Path $wdk "Include\$($ver.Name)\shared"),
    (Join-Path $wdk "Include\$($ver.Name)\ucrt"),
    (Join-Path $msvc 'include')
) -join ';'

$env:LIB = @(
    (Join-Path $wdk "Lib\$($ver.Name)\km\x64"),
    (Join-Path $msvc 'lib\x64')
) -join ';'

Push-Location $here
try {
    Remove-Item kmem.obj, kmem.sys -Force -ErrorAction SilentlyContinue

    & $cl.FullName /nologo /TC /c /W4 /WX- /kernel /Zi /GS- /D_AMD64_=1 /D_WIN64 /Fokmem.obj kmem.c
    if ($LASTEXITCODE -ne 0) { throw 'cl failed' }

    $link = Join-Path $cl.Directory.FullName 'link.exe'
    & $link /nologo /DRIVER /ENTRY:DriverEntry /SUBSYSTEM:NATIVE /NODEFAULTLIB `
            /RELEASE /DEBUG /OUT:kmem.sys kmem.obj `
            ntoskrnl.lib hal.lib BufferOverflowK.lib
    if ($LASTEXITCODE -ne 0) { throw 'link failed' }

    Get-Item kmem.sys | Select-Object FullName, Length, LastWriteTime
} finally { Pop-Location }
