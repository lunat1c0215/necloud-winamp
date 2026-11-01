<#
  抓取 Winamp 内某个原生窗口（默认 "Album Art" / "专辑画面"）的位图。
  用法:
    powershell -ExecutionPolicy Bypass -File .\tools\capture-albumart.ps1
    powershell -ExecutionPolicy Bypass -File .\tools\capture-albumart.ps1 -TitleRegex 'Album Art|专辑画面' -Out .\out\albumart.png
  说明:
    优先 PrintWindow(PW_RENDERFULLCONTENT)，可在窗口被遮挡时抓到内容；
    若目标窗口自己绘制且不响应 WM_PRINT，自动回退到屏幕 BitBlt。
#>
param(
  [string]$ProcessName = 'winamp',
  [string]$TitleRegex  = 'Album Art|专辑画面',
  [string]$Out         = 'E:\Documents\ChatGPT\winamp\out\albumart.png'
)

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing

$cs = @'
using System;
using System.Text;
using System.Collections.Generic;
using System.Runtime.InteropServices;

public class Win32Cap {
  public delegate bool EnumProc(IntPtr h, IntPtr l);
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }

  [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc cb, IntPtr l);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetWindowTextW(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassNameW(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr hdc, uint flags);
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
  [DllImport("user32.dll")] public static extern bool IsWindow(IntPtr h);

  public static void DpiAware() { try { SetProcessDPIAware(); } catch {} }

  public static List<IntPtr> Find(uint pid, string title) {
    var list = new List<IntPtr>();
    var re = new System.Text.RegularExpressions.Regex(title,
        System.Text.RegularExpressions.RegexOptions.IgnoreCase);
    EnumWindows((h, l) => {
      uint p; GetWindowThreadProcessId(h, out p);
      if (p != pid) return true;
      var sb = new StringBuilder(512); GetWindowTextW(h, sb, 512);
      if (sb.Length > 0 && re.IsMatch(sb.ToString())) list.Add(h);
      return true;
    }, IntPtr.Zero);
    return list;
  }

  public static string Title(IntPtr h) {
    var sb = new StringBuilder(512); GetWindowTextW(h, sb, 512); return sb.ToString();
  }
  public static string Cls(IntPtr h) {
    var sb = new StringBuilder(256); GetClassNameW(h, sb, 256); return sb.ToString();
  }
}
'@
Add-Type -TypeDefinition $cs -Language CSharp
[Win32Cap]::DpiAware()

$proc = Get-Process -Name $ProcessName -ErrorAction Stop | Select-Object -First 1
$hwnds = [Win32Cap]::Find([uint32]$proc.Id, $TitleRegex)
if ($hwnds.Count -eq 0) { throw "在 $ProcessName (pid=$($proc.Id)) 中找不到标题匹配 /$TitleRegex/ 的窗口" }

$h = $hwnds[0]
$r = New-Object Win32Cap+RECT
[void][Win32Cap]::GetWindowRect($h, [ref]$r)
$w = $r.R - $r.L; $ht = $r.B - $r.T
Write-Host ("hwnd=0x{0:X}  class={1}  title='{2}'  rect={3},{4} {5}x{6}  visible={7}" -f `
  $h.ToInt64(), [Win32Cap]::Cls($h), [Win32Cap]::Title($h), $r.L, $r.T, $w, $ht, [Win32Cap]::IsWindowVisible($h))

$dir = Split-Path -Parent $Out
if ($dir -and -not (Test-Path $dir)) { New-Item -ItemType Directory -Force -Path $dir | Out-Null }

$bmp = New-Object System.Drawing.Bitmap($w, $ht, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
$g = [System.Drawing.Graphics]::FromImage($bmp)
$g.Clear([System.Drawing.Color]::Black)
$hdc = $g.GetHdc()
$ok = [Win32Cap]::PrintWindow($h, $hdc, 2)   # PW_RENDERFULLCONTENT
$g.ReleaseHdc($hdc)
$g.Dispose()

$mode = 'PrintWindow'
if (-not $ok) {
  $bmp.Dispose()
  $bmp = New-Object System.Drawing.Bitmap($w, $ht, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
  $g = [System.Drawing.Graphics]::FromImage($bmp)
  $g.CopyFromScreen($r.L, $r.T, 0, 0, (New-Object System.Drawing.Size($w, $ht)))
  $g.Dispose()
  $mode = 'BitBlt(screen)'
}
$bmp.Save($Out, [System.Drawing.Imaging.ImageFormat]::Png)

# 粗略空白检测：采样网格统计不同颜色数
$colors = @{}
for ($y = 2; $y -lt $ht - 2; $y += 7) {
  for ($x = 2; $x -lt $w - 2; $x += 7) {
    $c = $bmp.GetPixel($x, $y).ToArgb()
    if (-not $colors.ContainsKey($c)) { $colors[$c] = 1 }
  }
}
$bmp.Dispose()
Write-Host ("saved: {0}  ({1} bytes)  mode={2}  采样颜色数={3}" -f $Out, (Get-Item $Out).Length, $mode, $colors.Count)
