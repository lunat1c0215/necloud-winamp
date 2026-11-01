param([Parameter(Mandatory=$true)][string]$Skin)
$ErrorActionPreference = "Stop"
Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
public static class SkinSwitch {
  [DllImport("kernel32.dll", SetLastError=true)] public static extern IntPtr OpenProcess(uint access, bool inherit, uint pid);
  [DllImport("kernel32.dll", SetLastError=true)] public static extern IntPtr VirtualAllocEx(IntPtr h, IntPtr addr, uint size, uint type, uint protect);
  [DllImport("kernel32.dll", SetLastError=true)] public static extern bool WriteProcessMemory(IntPtr h, IntPtr addr, byte[] buf, uint size, out UIntPtr written);
  [DllImport("kernel32.dll", SetLastError=true)] public static extern bool VirtualFreeEx(IntPtr h, IntPtr addr, uint size, uint type);
  [DllImport("kernel32.dll", SetLastError=true)] public static extern bool CloseHandle(IntPtr h);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr SendMessage(IntPtr hwnd, uint msg, IntPtr w, IntPtr l);
  [DllImport("user32.dll")] public static extern bool IsWindow(IntPtr h);
}
"@
$p = Get-Process winamp -ErrorAction Stop | Select-Object -First 1
$hwnd = $p.MainWindowHandle
if ($hwnd -eq [IntPtr]::Zero) { throw "no main window" }
$bytes = [Text.Encoding]::Unicode.GetBytes($Skin + [char]0)
$h = [SkinSwitch]::OpenProcess(0x0438, $false, [uint32]$p.Id)
if ($h -eq [IntPtr]::Zero) { throw "OpenProcess failed $([Runtime.InteropServices.Marshal]::GetLastWin32Error())" }
$mem = [SkinSwitch]::VirtualAllocEx($h, [IntPtr]::Zero, [uint32]$bytes.Length, 0x3000, 0x04)
$written = [UIntPtr]::Zero
[void][SkinSwitch]::WriteProcessMemory($h, $mem, $bytes, [uint32]$bytes.Length, [ref]$written)
$sw = [Diagnostics.Stopwatch]::StartNew()
[void][SkinSwitch]::SendMessage($hwnd, 0x0400, $mem, [IntPtr]199)
$sw.Stop()
[void][SkinSwitch]::VirtualFreeEx($h, $mem, [uint32]0, 0x8000)
[void][SkinSwitch]::CloseHandle($h)
Write-Host ("skin sent: {0}  sendMs={1:N1}  written={2}" -f $Skin, $sw.Elapsed.TotalMilliseconds, $written)



