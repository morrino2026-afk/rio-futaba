$lines = @()
Get-CimInstance Win32_Process -Filter "Name='GenshinImpact.exe'" | ForEach-Object {
    $lines += "pid=$($_.ProcessId) path=$($_.ExecutablePath)"
    $lines += "cmd=$($_.CommandLine)"
}
Get-Process -Name GenshinImpact -ErrorAction SilentlyContinue | ForEach-Object {
    $lines += "title=[$($_.MainWindowTitle)]"
}
$lines += "--- files with MoleMole ---"
$root = 'C:\Program Files\HoYoPlay\games\Genshin Impact game'
Get-ChildItem $root -File | Where-Object { $_.Length -gt 1MB } | ForEach-Object {
    $fs = [IO.File]::OpenRead($_.FullName)
    $buf = New-Object byte[] (4MB)
    $n = $fs.Read($buf, 0, $buf.Length)
    $fs.Close()
    $s = [Text.Encoding]::ASCII.GetString($buf, 0, $n)
    if ($s.Contains('MoleMole')) { $lines += "MoleMole in $($_.Name)" }
}
$lines | Out-File -Encoding ascii C:\Project\elev-test.txt
