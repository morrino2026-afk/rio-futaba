$id = [Security.Principal.WindowsIdentity]::GetCurrent()
$pr = New-Object Security.Principal.WindowsPrincipal($id)
$lines = @()
$lines += "admin=$($pr.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator))"
$lines += "user=$($id.Name)"
$p = Get-Process -Id 15400 -ErrorAction SilentlyContinue
if ($p) {
    try {
        $mods = $p.Modules | Where-Object { $_.ModuleName -match 'GameAssembly|mhyp|Genshin|UnityPlayer|il2cpp' }
        foreach ($m in $mods) {
            $lines += ("{0} base=0x{1:X} size={2}" -f $m.ModuleName, [int64]$m.BaseAddress, $m.ModuleMemorySize)
        }
        if (-not $mods) { $lines += "no matching modules" }
    } catch {
        $lines += "modules error: $($_.Exception.Message)"
    }
} else {
    $lines += "pid 15400 gone"
}
$lines | Out-File -Encoding ascii C:\Project\elev-test.txt
