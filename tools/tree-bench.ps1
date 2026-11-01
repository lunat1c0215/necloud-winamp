param([int]$Rounds = 20)
$ErrorActionPreference = "Stop"
Add-Type -TypeDefinition @"
using System;
using System.Text;
using System.Runtime.InteropServices;
public class TreeB {
  public delegate bool EnumProc(IntPtr h, IntPtr l);
  [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc cb, IntPtr l);
  [DllImport("user32.dll")] public static extern bool EnumChildWindows(IntPtr p, EnumProc cb, IntPtr l);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassNameW(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetWindowTextW(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint p);
  [DllImport("user32.dll")] public static extern IntPtr SendMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
  public static string Cls(IntPtr h) { var s = new StringBuilder(128); GetClassNameW(h, s, 128); return s.ToString(); }
  public static string Txt(IntPtr h) { var s = new StringBuilder(256); GetWindowTextW(h, s, 256); return s.ToString(); }
  public static IntPtr FindTree(uint pid) {
    IntPtr found = IntPtr.Zero;
    EnumWindows((h, l) => {
      uint p; GetWindowThreadProcessId(h, out p);
      if (p != pid || Cls(h) != "Winamp Gen" || !Txt(h).Contains("\u5a92\u4f53\u5e93")) return true;
      EnumChildWindows(h, (c, l2) => { if (Cls(c) == "SysTreeView32") { found = c; return false; } return true; }, IntPtr.Zero);
      return found == IntPtr.Zero;
    }, IntPtr.Zero);
    return found;
  }
}
"@
$p = Get-Process winamp | Select-Object -First 1
$tree = [TreeB]::FindTree([uint32]$p.Id)
if ($tree -eq [IntPtr]::Zero) { throw "tree not found" }
Write-Host ("tree={0}" -f $tree)
$times = New-Object System.Collections.Generic.List[double]
for ($i = 0; $i -lt $Rounds; $i++) {
  $sw = [Diagnostics.Stopwatch]::StartNew()
  [void][TreeB]::SendMessage($tree, 0x0115, [IntPtr]1, [IntPtr]::Zero)
  $sw.Stop(); $times.Add($sw.Elapsed.TotalMilliseconds); Start-Sleep -Milliseconds 20
}
$sorted = $times | Sort-Object
$n = $sorted.Count
Write-Host ("tree scroll n={0} avg={1:N2} p50={2:N2} p95={3:N2} max={4:N2} over16={5}" -f $n, (($sorted|Measure-Object -Average).Average), $sorted[[int]($n*0.5)], $sorted[[int]($n*0.95)], $sorted[$n-1], (($sorted|Where-Object{$_ -gt 16}).Count))