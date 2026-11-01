param(
  [ValidateSet("baseline","clipsiblings","composited","notheme","noedge","all")]
  [string]$Variant = "baseline",
  [int]$Rounds = 20
)
$ErrorActionPreference = "Stop"
Add-Type -TypeDefinition @"
using System;
using System.Text;
using System.Runtime.InteropServices;
public class FP {
  public delegate bool EnumProc(IntPtr h, IntPtr l);
  [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc cb, IntPtr l);
  [DllImport("user32.dll")] public static extern bool EnumChildWindows(IntPtr p, EnumProc cb, IntPtr l);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassNameW(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetWindowTextW(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint p);
  [DllImport("user32.dll")] public static extern IntPtr SendMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
  [DllImport("user32.dll")] public static extern IntPtr GetParent(IntPtr h);
  [DllImport("user32.dll", EntryPoint="GetWindowLongW")] public static extern int GetWindowLong(IntPtr h, int i);
  [DllImport("user32.dll", EntryPoint="SetWindowLongW")] public static extern int SetWindowLong(IntPtr h, int i, int v);
  [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint flags);
  [DllImport("uxtheme.dll", CharSet=CharSet.Unicode)] public static extern int SetWindowTheme(IntPtr h, string app, string id);
  public static string Cls(IntPtr h) { var s = new StringBuilder(128); GetClassNameW(h, s, 128); return s.ToString(); }
  public static string Txt(IntPtr h) { var s = new StringBuilder(256); GetWindowTextW(h, s, 256); return s.ToString(); }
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
  public static void Stat(string tag, double[] t) {
    Array.Sort(t);
    double sum = 0; foreach (var v in t) sum += v;
    int over = 0; foreach (var v in t) if (v > 16) over++;
    Console.WriteLine("{0} n={1} avg={2:F2} p50={3:F2} p95={4:F2} max={5:F2} over16={6}",
      tag, t.Length, sum / t.Length, t[t.Length / 2], t[(int)Math.Min(t.Length - 1, Math.Ceiling(t.Length * 0.95) - 1)], t[t.Length - 1], over);
  }
}
"@

$WS_CLIPSIBLINGS = 0x04000000
$WS_EX_COMPOSITED = 0x02000000
$WS_EX_CLIENTEDGE = 0x00000200

$p = Get-Process winamp | Select-Object -First 1
$pid32 = [uint32]$p.Id
$list = [FP]::FindList($pid32)
if ($list -eq [IntPtr]::Zero) { throw "list not found" }
$view = [FP]::GetParent($list)
$tree = [FP]::FindTree($pid32)

$style = [FP]::GetWindowLong($list, -16)
$ex = [FP]::GetWindowLong($list, -20)
$vstyle = [FP]::GetWindowLong($view, -16)

switch ($Variant) {
  "clipsiblings" {
    [void][FP]::SetWindowLong($list, -16, $style -bor $WS_CLIPSIBLINGS)
    [void][FP]::SetWindowLong($view, -16, $vstyle -bor $WS_CLIPSIBLINGS)
  }
  "composited" {
    [void][FP]::SetWindowLong($list, -20, $ex -bor $WS_EX_COMPOSITED)
  }
  "notheme" {
    [void][FP]::SetWindowTheme($list, "", "")
  }
  "noedge" {
    [void][FP]::SetWindowLong($list, -20, $ex -band (-bnot $WS_EX_CLIENTEDGE))
  }
  "all" {
    [void][FP]::SetWindowLong($list, -16, $style -bor $WS_CLIPSIBLINGS)
    [void][FP]::SetWindowLong($view, -16, $vstyle -bor $WS_CLIPSIBLINGS)
    [void][FP]::SetWindowTheme($list, "", "")
    [void][FP]::SetWindowLong($list, -20, $ex -band (-bnot $WS_EX_CLIENTEDGE))
  }
}
if ($Variant -ne "baseline" -and $Variant -ne "notheme") {
  [void][FP]::SetWindowPos($list, [IntPtr]::Zero, 0, 0, 0, 0, 0x0037)  # NOMOVE|NOSIZE|NOZORDER|NOACTIVATE|FRAMECHANGED
}
Start-Sleep -Milliseconds 500

Write-Host ("variant={0} list={1} view={2} style=0x{3:X8} ex=0x{4:X8}" -f $Variant, $list, $view, ([FP]::GetWindowLong($list,-16)), ([FP]::GetWindowLong($list,-20)))

$t = New-Object 'double[]' $Rounds
for ($i = 0; $i -lt $Rounds; $i++) {
  $sw = [Diagnostics.Stopwatch]::StartNew()
  [void][FP]::SendMessage($list, 0x1014, [IntPtr]1, [IntPtr]::Zero)   # LVM_SCROLL
  $sw.Stop(); $t[$i] = $sw.Elapsed.TotalMilliseconds; Start-Sleep -Milliseconds 25
}
[FP]::Stat("list LVM_SCROLL", $t)

if ($tree -ne [IntPtr]::Zero) {
  $t2 = New-Object 'double[]' ([Math]::Max(8, $Rounds / 2))
  for ($i = 0; $i -lt $t2.Length; $i++) {
    $sw = [Diagnostics.Stopwatch]::StartNew()
    [void][FP]::SendMessage($tree, 0x0115, [IntPtr]1, [IntPtr]::Zero)  # WM_VSCROLL
    $sw.Stop(); $t2[$i] = $sw.Elapsed.TotalMilliseconds; Start-Sleep -Milliseconds 25
  }
  [FP]::Stat("tree WM_VSCROLL", $t2)
}
