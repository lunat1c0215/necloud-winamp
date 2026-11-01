param(
  [ValidateSet("on","off")][string]$Composited = "on",
  [int]$Rounds = 10
)
$ErrorActionPreference = "Stop"
Add-Type -TypeDefinition @"
using System;using System.Text;using System.Runtime.InteropServices;
public class RP {
  public delegate bool E(IntPtr h,IntPtr l);
  [DllImport("user32.dll")]public static extern bool EnumWindows(E c,IntPtr l);
  [DllImport("user32.dll")]public static extern bool EnumChildWindows(IntPtr p,E c,IntPtr l);
  [DllImport("user32.dll",CharSet=CharSet.Unicode)]public static extern int GetClassNameW(IntPtr h,StringBuilder s,int n);
  [DllImport("user32.dll")]public static extern IntPtr GetParent(IntPtr h);
  [DllImport("user32.dll",EntryPoint="GetWindowLongW")]public static extern int GetWindowLong(IntPtr h,int i);
  [DllImport("user32.dll",EntryPoint="SetWindowLongW")]public static extern int SetWindowLong(IntPtr h,int i,int v);
  [DllImport("user32.dll")]public static extern bool SetWindowPos(IntPtr h,IntPtr a,int x,int y,int cx,int cy,uint f);
  [DllImport("user32.dll")]public static extern bool InvalidateRect(IntPtr h,IntPtr r,bool e);
  [DllImport("user32.dll")]public static extern bool UpdateWindow(IntPtr h);
  [DllImport("user32.dll")]public static extern IntPtr SendMessage(IntPtr h,uint m,IntPtr w,IntPtr l);
  public static string C(IntPtr h){var s=new StringBuilder(128);GetClassNameW(h,s,128);return s.ToString();}
  public static IntPtr Find(){IntPtr f=IntPtr.Zero;EnumWindows((h,l)=>{EnumChildWindows(h,(c,l2)=>{if(C(c)=="SysListView32"){var p=GetParent(c);if(p!=IntPtr.Zero&&C(p)=="NECloud.MLView"){f=c;return false;}}return true;},IntPtr.Zero);return f==IntPtr.Zero;},IntPtr.Zero);return f;}
  public static void Stat(string tag,double[] t){Array.Sort(t);double s=0;foreach(var v in t)s+=v;int o=0;foreach(var v in t)if(v>16)o++;
    Console.WriteLine("{0} n={1} avg={2:F2} p50={3:F2} p95={4:F2} max={5:F2} over16={6}",tag,t.Length,s/t.Length,t[t.Length/2],t[(int)Math.Min(t.Length-1,Math.Ceiling(t.Length*0.95)-1)],t[t.Length-1],o);}
}
"@
$l = [RP]::Find()
if ($l -eq [IntPtr]::Zero) { throw "no list" }
$ex = [RP]::GetWindowLong($l, -20)
$newEx = if ($Composited -eq "on") { $ex -bor 0x02000000 } else { $ex -band (-bnot 0x02000000) }
[void][RP]::SetWindowLong($l, -20, $newEx)
[void][RP]::SetWindowPos($l, [IntPtr]::Zero, 0, 0, 0, 0, 0x0037)
Start-Sleep -Milliseconds 600
Write-Host ("composited={0} ex=0x{1:X8}" -f $Composited, [RP]::GetWindowLong($l, -20))

$t = New-Object 'double[]' $Rounds
for ($i = 0; $i -lt $Rounds; $i++) {
  $sw = [Diagnostics.Stopwatch]::StartNew()
  [void][RP]::InvalidateRect($l, [IntPtr]::Zero, $false)
  [void][RP]::UpdateWindow($l)
  $sw.Stop(); $t[$i] = $sw.Elapsed.TotalMilliseconds; Start-Sleep -Milliseconds 40
}
[RP]::Stat("full repaint", $t)

$t2 = New-Object 'double[]' 20
for ($i = 0; $i -lt 20; $i++) {
  $sw = [Diagnostics.Stopwatch]::StartNew()
  [void][RP]::SendMessage($l, 0x0115, [IntPtr]1, [IntPtr]::Zero)
  $sw.Stop(); $t2[$i] = $sw.Elapsed.TotalMilliseconds; Start-Sleep -Milliseconds 25
}
[RP]::Stat("WM_VSCROLL", $t2)
