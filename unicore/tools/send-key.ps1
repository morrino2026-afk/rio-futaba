param([int]$vk)
Add-Type -TypeDefinition @'
using System;
using System.Text;
using System.Runtime.InteropServices;
public class SendKey {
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
$cb = [SendKey+EnumProc]{
  param($h, $l)
  $p = 0
  [SendKey]::GetWindowThreadProcessId($h, [ref]$p) | Out-Null
  if ($p -eq $target) {
    $c = New-Object System.Text.StringBuilder 256
    [SendKey]::GetClassName($h, $c, 256) | Out-Null
    if ($c.ToString() -eq 'unicore_overlay') { $script:hwnd = $h; return $false }
  }
  return $true
}
[SendKey]::EnumWindows($cb, [IntPtr]::Zero) | Out-Null
[SendKey]::SetForegroundWindow($hwnd) | Out-Null
Start-Sleep -Milliseconds 300
[SendKey]::keybd_event([byte]$vk, 0, 0, [UIntPtr]::Zero)
Start-Sleep -Milliseconds 80
[SendKey]::keybd_event([byte]$vk, 0, 2, [UIntPtr]::Zero)
Start-Sleep -Milliseconds 200
