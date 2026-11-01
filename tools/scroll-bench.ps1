param([int]$Rounds = 20)
$ErrorActionPreference = "Stop"
Add-Type -TypeDefinition @"
using System;
using System.Text;
using System.Collections.Generic;
using System.Runtime.InteropServices;
public class MlList {
  public delegate bool EnumProc(IntPtr h, IntPtr l);
  [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc cb, IntPtr l);
  [DllImport("user32.dll")] public static extern bool EnumChildWindows(IntPtr p, EnumProc cb, IntPtr l);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassNameW(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint p);
  [DllImport("user32.dll")] public static extern IntPtr SendMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
  public static string Cls(IntPtr h) { var s = new StringBuilder(128); GetClassNameW(h, s, 128); return s.ToString(); }
  public static IntPtr FindView(uint pid) {
    IntPtr found = IntPtr.Zero;
    EnumWindows((h, l) => {
      uint p; GetWindowThreadProcessId(h, out p);
      if (p != pid) return true;
      EnumChildWindows(h, (c, l2) => { if (Cls(c) == "NECloud.MLView") { found = c; return false; } return true; }, IntPtr.Zero);
      if (found != IntPtr.Zero) return false;
      return true;
    }, IntPtr.Zero);
    return found;
  }
  public static IntPtr FindChild(IntPtr parent, string cls) {
    IntPtr found = IntPtr.Zero;
    EnumChildWindows(parent, (h, l) => { if (Cls(h) == cls) { found = h; return false; } return true; }, IntPtr.Zero);
    return found;
  }
}
"@
$p = Get-Process winamp | Select-Object -First 1
$view = [MlList]::FindView([uint32]$p.Id)
if ($view -eq [IntPtr]::Zero) { throw "NECloud.MLView not found" }
$list = [MlList]::FindChild($view, "SysListView32")
$count = [int][MlList]::SendMessage($list, 0x1004, [IntPtr]::Zero, [IntPtr]::Zero)
Write-Host ("view={0} list={1} items={2}" -f $view, $list, $count)
$times = New-Object System.Collections.Generic.List[double]
for ($i = 0; $i -lt $Rounds; $i++) {
  $sw = [Diagnostics.Stopwatch]::StartNew()
  [void][MlList]::SendMessage($list, 0x0115, [IntPtr]1, [IntPtr]::Zero)
  $sw.Stop(); $times.Add($sw.Elapsed.TotalMilliseconds); Start-Sleep -Milliseconds 20
}
$lvm = New-Object System.Collections.Generic.List[double]
for ($i = 0; $i -lt $Rounds; $i++) {
  $sw = [Diagnostics.Stopwatch]::StartNew()
  [void][MlList]::SendMessage($list, 0x1014, [IntPtr]::Zero, [IntPtr]32)   # LVM_SCROLL 0,32
  $sw.Stop(); $lvm.Add($sw.Elapsed.TotalMilliseconds); Start-Sleep -Milliseconds 20
}
foreach ($pair in @(@("WM_VSCROLL",$times), @("LVM_SCROLL",$lvm))) {
  $sorted = $pair[1] | Sort-Object
  $n = $sorted.Count
  Write-Host ("{0} n={1} avg={2:N2} p50={3:N2} p95={4:N2} max={5:N2} over16={6}" -f $pair[0], $n, (($sorted|Measure-Object -Average).Average), $sorted[[int]($n*0.5)], $sorted[[int]($n*0.95)], $sorted[$n-1], (($sorted|Where-Object{$_ -gt 16}).Count))
}