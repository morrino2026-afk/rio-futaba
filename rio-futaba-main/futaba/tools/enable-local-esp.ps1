Add-Type -TypeDefinition @'
using System;
using System.Text;
using System.Runtime.InteropServices;
public class MenuClick {
  public delegate bool EnumProc(IntPtr h, IntPtr l);
  [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc cb, IntPtr l);
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassName(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] public static extern void mouse_event(uint flags, uint dx, uint dy, uint data, UIntPtr extra);
}
'@
$target = (Get-Process -Name unicore | Select-Object -First 1).Id
$hwnd = [IntPtr]::Zero
$cb = [MenuClick+EnumProc]{
  param($h, $l)
  $p = 0
  [MenuClick]::GetWindowThreadProcessId($h, [ref]$p) | Out-Null
  if ($p -eq $target) {
    $c = New-Object System.Text.StringBuilder 256
    [MenuClick]::GetClassName($h, $c, 256) | Out-Null
    if ($c.ToString() -eq 'unicore_overlay') { $script:hwnd = $h; return $false }
  }
  return $true
}
[MenuClick]::EnumWindows($cb, [IntPtr]::Zero) | Out-Null
[MenuClick]::SetForegroundWindow($hwnd) | Out-Null
Start-Sleep -Milliseconds 300
[MenuClick]::keybd_event(0x2D, 0, 0, [UIntPtr]::Zero)
Start-Sleep -Milliseconds 80
[MenuClick]::keybd_event(0x2D, 0, 2, [UIntPtr]::Zero)
Start-Sleep -Milliseconds 500
[MenuClick]::SetCursorPos(100, 378) | Out-Null
Start-Sleep -Milliseconds 200
[MenuClick]::mouse_event(0x0002, 0, 0, 0, [UIntPtr]::Zero)
Start-Sleep -Milliseconds 80
[MenuClick]::mouse_event(0x0004, 0, 0, 0, [UIntPtr]::Zero)
Start-Sleep -Milliseconds 300
