param([int]$Seconds = 5, [string]$Title = "")
$ErrorActionPreference = "Stop"
Add-Type -TypeDefinition @"
using System;
using System.Text;
using System.Collections.Generic;
using System.Runtime.InteropServices;
public class Lat {
  public delegate bool EnumProc(IntPtr h, IntPtr l);
  [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc cb, IntPtr l);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetWindowTextW(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassNameW(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint p);
  [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
  [DllImport("user32.dll", SetLastError=true)] public static extern IntPtr SendMessageTimeout(IntPtr h, uint msg, IntPtr w, IntPtr l, uint flags, uint timeout, out IntPtr res);
  public static IntPtr Find(uint pid, string title) {
    IntPtr found = IntPtr.Zero;
    EnumWindows((h, l) => {
      uint p; GetWindowThreadProcessId(h, out p);
      if (p != pid || !IsWindowVisible(h)) return true;
      var t = new StringBuilder(256); GetWindowTextW(h, t, 256);
      var c = new StringBuilder(64); GetClassNameW(h, c, 64);
      if (c.ToString() != "BaseWindow_RootWnd" && c.ToString() != "Winamp v1.x") return true;
      if (title.Length > 0 && t.ToString() != title) return true;
      found = h; return false;
    }, IntPtr.Zero);
    return found;
  }
}
"@
$p = Get-Process winamp | Select-Object -First 1
$hwnd = [Lat]::Find([uint32]$p.Id, $Title)
if ($hwnd -eq [IntPtr]::Zero) { throw "winamp main window not found" }
$times = New-Object System.Collections.Generic.List[double]
$sw = [Diagnostics.Stopwatch]::StartNew()
$deadline = $sw.Elapsed.TotalSeconds + $Seconds
while ($sw.Elapsed.TotalSeconds -lt $deadline) {
  $t = [Diagnostics.Stopwatch]::StartNew()
  $r = [IntPtr]::Zero
  [void][Lat]::SendMessageTimeout($hwnd, 0, [IntPtr]::Zero, [IntPtr]::Zero, 2, 2000, [ref]$r)
  $t.Stop()
  $times.Add($t.Elapsed.TotalMilliseconds)
  Start-Sleep -Milliseconds 15
}
$sorted = $times | Sort-Object
$n = $sorted.Count
Write-Host ("samples={0} avg={1:N2} p50={2:N2} p95={3:N2} max={4:N2} over50={5}" -f `
  $n, (($sorted | Measure-Object -Average).Average), $sorted[[int]($n*0.5)], $sorted[[int]($n*0.95)], $sorted[$n-1], (($sorted | Where-Object { $_ -gt 50 }).Count))
