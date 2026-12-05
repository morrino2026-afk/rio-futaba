Add-Type -TypeDefinition @'
using System;
using System.Text;
using System.Runtime.InteropServices;
public class PClick {
  public delegate bool EnumProc(IntPtr h, IntPtr l);
  [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc cb, IntPtr l);
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassName(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint msg, IntPtr w, IntPtr l);
  [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
}
'@
$target = (Get-Process -Name unicore | Select-Object -First 1).Id
$hwnd = [IntPtr]::Zero
$cb = [PClick+EnumProc]{
  param($h, $l)
  $p = 0
  [PClick]::GetWindowThreadProcessId($h, [ref]$p) | Out-Null
  if ($p -eq $target) {
    $c = New-Object System.Text.StringBuilder 256
    [PClick]::GetClassName($h, $c, 256) | Out-Null
    if ($c.ToString() -eq 'unicore_overlay') { $script:hwnd = $h; return $false }
  }
  return $true
}
[PClick]::EnumWindows($cb, [IntPtr]::Zero) | Out-Null
"hwnd=$hwnd visible=$([PClick]::IsWindowVisible($hwnd))"
$lp = [IntPtr]((52 -shl 16) -bor 40)
"down=$([PClick]::PostMessage($hwnd, 0x0201, [IntPtr]1, $lp))"
Start-Sleep -Milliseconds 150
"up=$([PClick]::PostMessage($hwnd, 0x0202, [IntPtr]::Zero, $lp))"
Start-Sleep -Seconds 1
