param([int]$Show = 1)
# Show/hide only the SysListView32 inside NECloud.MLView, keep the view frame visible.
Add-Type -TypeDefinition @"
using System;
using System.Text;
using System.Runtime.InteropServices;
public class TL {
  public delegate bool EnumProc(IntPtr h, IntPtr l);
  [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc cb, IntPtr l);
  [DllImport("user32.dll")] public static extern bool EnumChildWindows(IntPtr p, EnumProc cb, IntPtr l);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassNameW(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint p);
  [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int cmd);
  [DllImport("user32.dll")] public static extern IntPtr GetParent(IntPtr h);
  public static string Cls(IntPtr h) { var s = new StringBuilder(128); GetClassNameW(h, s, 128); return s.ToString(); }
  public static IntPtr FindList(uint pid) {
    IntPtr found = IntPtr.Zero;
    EnumWindows((h, l) => {
      uint p; GetWindowThreadProcessId(h, out p);
      if (p != pid) return true;
      EnumChildWindows(h, (c, l2) => {
        if (Cls(c) != "SysListView32") return true;
        IntPtr par = GetParent(c);
        if (par != IntPtr.Zero && Cls(par) == "NECloud.MLView") { found = c; return false; }
        return true;
      }, IntPtr.Zero);
      return found == IntPtr.Zero;
    }, IntPtr.Zero);
    return found;
  }
}
"@
$p = Get-Process winamp | Select-Object -First 1
$l = [TL]::FindList([uint32]$p.Id)
if ($l -eq [IntPtr]::Zero) { throw "no list" }
[void][TL]::ShowWindow($l, $(if ($Show -eq 1) { 5 } else { 0 }))
Write-Host ("list={0} show={1}" -f $l, $Show)
