# Installs the freshly built terminal build over a running futaba.exe.
# Self-elevates, stops the old process, swaps the binary, relaunches.
$ErrorActionPreference = 'Stop'

$id = [Security.Principal.WindowsIdentity]::GetCurrent()
$pr = New-Object Security.Principal.WindowsPrincipal($id)
if (-not $pr.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    Start-Process -FilePath powershell.exe -Verb RunAs -ArgumentList @(
        '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $MyInvocation.MyCommand.Path
    )
    exit
}

$root = 'C:\Project\unicore'
$src  = Join-Path $root 'run\verify\futaba.exe'
$dst  = Join-Path $root 'run\futaba.exe'
if (-not (Test-Path $src)) { throw "missing build: $src" }

Get-Process -Name futaba -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep -Milliseconds 600
Copy-Item -LiteralPath $src -Destination $dst -Force

& (Join-Path $root 'tools\launch-futaba.ps1')
