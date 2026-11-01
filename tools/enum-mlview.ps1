$ErrorActionPreference = "Stop"
Add-Type -TypeDefinition @"
using System;
using System.Text;
using System.Collections.Generic;
using System.Runtime.InteropServices;
public class WTree {
  public delegate bool EnumProc(IntPtr h, IntPtr l);
  [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc cb, IntPtr l);
  [DllImport("user32.dll")] public static extern bool EnumChildWindows(IntPtr parent, EnumProc cb, IntPtr l);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetWindowTextW(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassNameW(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint p);
  static string Title(IntPtr h) { var s = new StringBuilder(256); GetWindowTextW(h, s, 256); return s.ToString(); }
  static string Cls(IntPtr h) { var s = new StringBuilder(256); GetClassNameW(h, s, 256); return s.ToString(); }
  public static List<string> Walk(uint pid) {
    var lines = new List<string>();
    EnumWindows((h, l) => {
      uint p; GetWindowThreadProcessId(h, out p);
      if (p != pid) return true;
      string cls = Cls(h);
      lines.Add("TOP " + cls + " '" + Title(h) + "' hwnd=" + h);
      return true;
    }, IntPtr.Zero);
    return lines;
  }
  public static List<string> Children(IntPtr parent) {
    var lines = new List<string>();
    EnumChildWindows(parent, (c, l2) => {
      lines.Add("  child " + Cls(c) + " '" + Title(c) + "' hwnd=" + c);
      return true;
    }, IntPtr.Zero);
    return lines;
  }
}
"@
$p = Get-Process winamp | Select-Object -First 1
[WTree]::Walk([uint32]$p.Id) | ForEach-Object { Write-Host $_ }
Write-Host "---- children of ML-ish windows ----"
foreach ($h in @()) {
  $hh = [IntPtr]$h
  Write-Host ("PARENT {0}" -f $h)
  [WTree]::Children($hh) | ForEach-Object { Write-Host $_ }
}


