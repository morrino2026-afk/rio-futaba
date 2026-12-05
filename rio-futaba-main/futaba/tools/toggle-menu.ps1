Add-Type -TypeDefinition @'
using System;
using System.Text;
using System.Runtime.InteropServices;
public class MenuKey {
  public delegate bool EnumProc(IntPtr h, IntPtr l);
  [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc cb, IntPtr l);
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassName(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
}
'@
$target = (Get-Process -Name unicore | Select-Object -First 1).Id
$hwnd = [IntPtr]::Zero
$cb = [MenuKey+EnumProc]{
  param($h, $l)
  $p = 0
  [MenuKey]::GetWindowThreadProcessId($h, [ref]$p) | Out-Null
  if ($p -eq $target) {
    $c = New-Object System.Text.StringBuilder 256
    [MenuKey]::GetClassName($h, $c, 256) | Out-Null
    if ($c.ToString() -eq 'unicore_overlay') { $script:hwnd = $h; return $false }
  }
  return $true
}
[MenuKey]::EnumWindows($cb, [IntPtr]::Zero) | Out-Null
"overlay hwnd=$hwnd"
if ($hwnd -ne [IntPtr]::Zero) {
  [MenuKey]::SetForegroundWindow($hwnd) | Out-Null
  Start-Sleep -Milliseconds 400
  [MenuKey]::keybd_event(0x2D, 0, 0, [UIntPtr]::Zero)
  Start-Sleep -Milliseconds 100
  [MenuKey]::keybd_event(0x2D, 0, 2, [UIntPtr]::Zero)
}
