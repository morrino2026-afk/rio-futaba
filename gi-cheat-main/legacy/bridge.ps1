param([Parameter(Mandatory=$true)][string]$Request, [int]$TimeoutMs = 15000)

$dir = 'C:\gicheat'
$final = Join-Path $dir 'br2_req.txt'
$done = Join-Path $dir 'br2_done.txt'
$resp = Join-Path $dir 'br2_resp.bin'

$deadline = [DateTime]::UtcNow.AddMilliseconds($TimeoutMs)
while ([DateTime]::UtcNow -lt $deadline) {
    Remove-Item $done -ErrorAction SilentlyContinue
    try { [System.IO.File]::WriteAllText($final, $Request) } catch { }
    while ([DateTime]::UtcNow -lt $deadline -and -not (Test-Path $done)) {
        Start-Sleep -Milliseconds 40
    }
    if (-not (Test-Path $done)) { continue }
    $state = ''
    try { $state = [System.IO.File]::ReadAllText($done).Trim() } catch { }
    if ($state -eq '1') {
        $bytes = [System.IO.File]::ReadAllBytes($resp)
        [System.Text.Encoding]::ASCII.GetString($bytes)
        return
    }
    Start-Sleep -Milliseconds 150
}
throw "bridge timeout for: $Request"
