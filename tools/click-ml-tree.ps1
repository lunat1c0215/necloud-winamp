param([int]$X = 60, [int]$Y = 184)
$ErrorActionPreference = "Stop"
Add-Type -TypeDefinition @"
using System;
using System.Text;
using System.Collections.Generic;
using System.Runtime.InteropServices;
public class MlWin {
  public delegate bool EnumProc(IntPtr h, IntPtr l);
  [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc cb, IntPtr l);
  [DllImport("user32.dll")] public static extern bool EnumChildWindows(IntPtr p, EnumProc cb, IntPtr l);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetWindowTextW(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassNameW(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint p);
  [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
  public static string Cls(IntPtr h) { var s = new StringBuilder(128); GetClassNameW(h, s, 128); return s.ToString(); }
  public static string Txt(IntPtr h) { var s = new StringBuilder(256); GetWindowTextW(h, s, 256); return s.ToString(); }
  public static IntPtr FindMl(uint pid) {
    IntPtr found = IntPtr.Zero;
    EnumWindows((h, l) => {
      uint p; GetWindowThreadProcessId(h, out p);
      if (p != pid) return true;
      if (Cls(h) == "Winamp Gen" && Txt(h).Contains("\u5a92\u4f53\u5e93")) { found = h; return false; }
      return true;
    }, IntPtr.Zero);
    return found;
  }
  public static IntPtr FindTree(IntPtr parent) {
    IntPtr found = IntPtr.Zero;
    EnumChildWindows(parent, (h, l) => { if (Cls(h) == "SysTreeView32") { found = h; return false; } return true; }, IntPtr.Zero);
    return found;
  }
}
"@
$p = Get-Process winamp | Select-Object -First 1
$ml = [MlWin]::FindMl([uint32]$p.Id)
if ($ml -eq [IntPtr]::Zero) { throw "media library window not found" }
$tree = [MlWin]::FindTree($ml)
if ($tree -eq [IntPtr]::Zero) { throw "tree not found" }
$lp = [IntPtr](($Y -shl 16) -bor ($X -band 0xFFFF))
[void][MlWin]::PostMessage($tree, 0x0201, [IntPtr]1, $lp)
[void][MlWin]::PostMessage($tree, 0x0202, [IntPtr]0, $lp)
Write-Host ("ml={0} tree={1} click=({2},{3})" -f $ml, $tree, $X, $Y)