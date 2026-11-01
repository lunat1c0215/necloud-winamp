Add-Type -TypeDefinition @"
using System;
using System.Text;
using System.Collections.Generic;
using System.Runtime.InteropServices;
public class WSty {
  public delegate bool EnumProc(IntPtr h, IntPtr l);
  [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc cb, IntPtr l);
  [DllImport("user32.dll")] public static extern bool EnumChildWindows(IntPtr p, EnumProc cb, IntPtr l);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassNameW(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint p);
  [DllImport("user32.dll")] public static extern IntPtr GetWindowLongW(IntPtr h, int i);
  [DllImport("user32.dll")] public static extern IntPtr GetParent(IntPtr h);
  public static string Cls(IntPtr h) { var s = new StringBuilder(128); GetClassNameW(h, s, 128); return s.ToString(); }
  public static IntPtr FindView(uint pid) {
    IntPtr found = IntPtr.Zero;
    EnumWindows((h, l) => {
      uint p; GetWindowThreadProcessId(h, out p);
      if (p != pid) return true;
      EnumChildWindows(h, (c, l2) => { if (Cls(c) == "NECloud.MLView") { found = c; return false; } return true; }, IntPtr.Zero);
      return found == IntPtr.Zero;
    }, IntPtr.Zero);
    return found;
  }
  public static List<string> Chain(IntPtr h) {
    var list = new List<string>();
    int depth = 0;
    while (h != IntPtr.Zero && depth < 8) {
      long style = (long)GetWindowLongW(h, -16);
      long ex = (long)GetWindowLongW(h, -20);
      list.Add(String.Format("{0} cls={1} style=0x{2:X8} ex=0x{3:X8} layered={4} clipchildren={5} clipsiblings={6}",
        h, Cls(h), style, ex, (ex & 0x80000) != 0, (style & 0x02000000) != 0, (style & 0x04000000) != 0));
      h = GetParent(h); depth++;
    }
    return list;
  }
}
"@
$p = Get-Process winamp | Select-Object -First 1
$v = [WSty]::FindView([uint32]$p.Id)
if ($v -eq [IntPtr]::Zero) { throw "no view" }
[WSty]::Chain($v) | ForEach-Object { Write-Host $_ }