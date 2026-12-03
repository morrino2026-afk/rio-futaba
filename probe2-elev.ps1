$src = @"
using System;
using System.Text;
using System.Runtime.InteropServices;
public static class P {
  [DllImport("kernel32.dll", SetLastError=true)] public static extern IntPtr OpenProcess(uint access, bool inherit, int pid);
  [DllImport("kernel32.dll", SetLastError=true)] public static extern bool CloseHandle(IntPtr h);
  [DllImport("psapi.dll", SetLastError=true)] public static extern bool EnumProcessModules(IntPtr h, [Out] IntPtr[] mods, int cb, out int needed);
  [DllImport("psapi.dll", CharSet=CharSet.Unicode, SetLastError=true)] public static extern int GetModuleBaseNameW(IntPtr h, IntPtr mod, StringBuilder name, int n);
  [DllImport("kernel32.dll", SetLastError=true)] public static extern IntPtr CreateFileW(string name, uint access, uint share, IntPtr sa, uint disp, uint flags, IntPtr tmpl);
  [DllImport("kernel32.dll", SetLastError=true)] public static extern bool DeviceIoControl(IntPtr h, uint code, byte[] inBuf, int inSize, byte[] outBuf, int outSize, out int ret, IntPtr ov);
}
"@
Add-Type -TypeDefinition $src

$lines = @()
$procs = Get-Process -Name GenshinImpact -ErrorAction SilentlyContinue
foreach ($p in $procs) {
    $lines += "pid=$($p.Id)"
    $h = [P]::OpenProcess(0x0410, $false, $p.Id)  # QUERY_INFORMATION | VM_READ
    if ($h -eq [IntPtr]::Zero) {
        $lines += "OpenProcess failed: $([Runtime.InteropServices.Marshal]::GetLastWin32Error())"
        continue
    }
    $lines += "OpenProcess ok"
    $mods = New-Object IntPtr[] 1024
    $needed = 0
    if ([P]::EnumProcessModules($h, $mods, 1024 * [IntPtr]::Size, [ref]$needed)) {
        $count = [int]($needed / [IntPtr]::Size)
        $lines += "modules=$count"
        for ($i = 0; $i -lt [Math]::Min($count, 1024); $i++) {
            $sb = New-Object Text.StringBuilder 260
            $n = [P]::GetModuleBaseNameW($h, $mods[$i], $sb, 260)
            $name = $sb.ToString()
            if ($name -match 'GameAssembly|mhyp|Genshin|UnityPlayer|il2cpp') {
                $lines += ("{0} base=0x{1:X}" -f $name, [int64]$mods[$i])
            }
        }
    } else {
        $lines += "EnumProcessModules failed: $([Runtime.InteropServices.Marshal]::GetLastWin32Error())"
    }
    [P]::CloseHandle($h) | Out-Null
}

$dev = [P]::CreateFileW('\\.\GLOBALROOT\Device\GxKmd', 0xC0000000, 0, [IntPtr]::Zero, 3, 0, [IntPtr]::Zero)
$lines += "driver device handle: $dev err=$([Runtime.InteropServices.Marshal]::GetLastWin32Error())"
if ($dev -ne [IntPtr]::Zero -and $dev -ne [IntPtr](-1)) {
    $ping = New-Object byte[] 16
    $ret = 0
    $ok = [P]::DeviceIoControl($dev, 0x00220800, [byte[]]::new(8), 8, $ping, 16, [ref]$ret, [IntPtr]::Zero)
    $lines += "ping ok=$ok ret=$ret magic=0x$(([BitConverter]::ToUInt32($ping,0)).ToString('X'))"
    [P]::CloseHandle($dev) | Out-Null
}

$lines | Out-File -Encoding ascii C:\Project\elev-test.txt
