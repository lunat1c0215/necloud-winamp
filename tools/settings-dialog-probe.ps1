param(
    [int]$TabIndex = -1,
    [int]$PageIndex = -1,
    [string]$Capture = ""
)

$ErrorActionPreference = "Stop"
Add-Type -AssemblyName System.Drawing
Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
using System.Text;

public class SettingsProbe {
  public delegate bool EnumProc(IntPtr h, IntPtr l);

  [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc cb, IntPtr l);
  [DllImport("user32.dll")] public static extern bool EnumChildWindows(IntPtr p, EnumProc cb, IntPtr l);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassNameW(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetWindowTextW(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint p);
  [DllImport("user32.dll")] public static extern int GetDlgCtrlID(IntPtr h);
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
  [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int cmd);
  [DllImport("user32.dll")] public static extern IntPtr GetParent(IntPtr h);
  [DllImport("user32.dll")] public static extern IntPtr SendMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
  [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] public static extern void mouse_event(uint flags, uint dx, uint dy, uint data, UIntPtr extra);
  [DllImport("user32.dll")] public static extern IntPtr GetAncestor(IntPtr h, uint flags);
  [DllImport("kernel32.dll")] public static extern IntPtr OpenProcess(uint access, bool inherit, uint pid);
  [DllImport("kernel32.dll")] public static extern IntPtr VirtualAllocEx(IntPtr process, IntPtr address, UIntPtr size, uint type, uint protect);
  [DllImport("kernel32.dll")] public static extern bool VirtualFreeEx(IntPtr process, IntPtr address, UIntPtr size, uint type);
  [DllImport("kernel32.dll")] public static extern bool WriteProcessMemory(IntPtr process, IntPtr address, IntPtr buffer, UIntPtr size, out UIntPtr written);
  [DllImport("kernel32.dll")] public static extern bool CloseHandle(IntPtr handle);
  [DllImport("kernel32.dll")] public static extern uint GetCurrentThreadId();
  [DllImport("user32.dll")] public static extern bool AttachThreadInput(uint attach, uint attachTo, bool doAttach);
  [DllImport("user32.dll")] public static extern IntPtr SetFocus(IntPtr h);
  [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr dc, uint flags);

  [StructLayout(LayoutKind.Sequential)]
  public struct RECT { public int L, T, R, B; }

  [StructLayout(LayoutKind.Sequential)]
  public struct NMHDR { public IntPtr hwndFrom; public UIntPtr idFrom; public int code; }

  public static string ClassOf(IntPtr h) {
    var s = new StringBuilder(128); GetClassNameW(h, s, 128); return s.ToString();
  }

  public static string TextOf(IntPtr h) {
    var s = new StringBuilder(1024); GetWindowTextW(h, s, 1024); return s.ToString();
  }

  public static IntPtr FindDialog(uint pid) {
    IntPtr found = IntPtr.Zero;
    EnumWindows((h, l) => {
      uint p; GetWindowThreadProcessId(h, out p);
      if (p == pid && ClassOf(h) == "NECloud.SettingsWindow") {
        found = h; return false;
      }
      return true;
    }, IntPtr.Zero);
    return found;
  }

  public static int SelectTab(IntPtr tab, int index) {
    int previous = CurrentTab(tab);
    IntPtr root = GetAncestor(tab, 2); // GA_ROOT
    SetForegroundWindow(root);
    System.Threading.Thread.Sleep(150);
    RECT r; GetWindowRect(tab, out r);
    SetCursorPos(r.L + 25 + index * 48, r.T + 17);
    System.Threading.Thread.Sleep(50);
    mouse_event(0x0002, 0, 0, 0, UIntPtr.Zero); // LEFTDOWN
    System.Threading.Thread.Sleep(50);
    mouse_event(0x0004, 0, 0, 0, UIntPtr.Zero); // LEFTUP
    System.Threading.Thread.Sleep(250);
    return previous;
  }

  public static int CurrentTab(IntPtr tab) {
    return (int)SendMessage(tab, 0x130B, IntPtr.Zero, IntPtr.Zero); // TCM_GETCURSEL
  }

  public static int TabCount(IntPtr tab) {
    return (int)SendMessage(tab, 0x1304, IntPtr.Zero, IntPtr.Zero); // TCM_GETITEMCOUNT
  }

  public static IntPtr FindChildById(IntPtr root, int id) {
    IntPtr found = IntPtr.Zero;
    EnumChildWindows(root, (h, l) => {
      if (GetDlgCtrlID(h) == id) { found = h; return false; }
      return true;
    }, IntPtr.Zero);
    return found;
  }

  public static void ShowOnlyPage(IntPtr dialog, int page) {
    int[] probes = { 1001, 2001, 3001, 4001 };
    for (int i = 0; i < probes.Length; ++i) {
      IntPtr control = FindChildById(dialog, probes[i]);
      if (control == IntPtr.Zero) continue;
      ShowWindow(GetParent(control), i == page ? 5 : 0); // SW_SHOW / SW_HIDE
    }
  }

  public static string ListControls(IntPtr root) {
    var result = new StringBuilder();
    EnumChildWindows(root, (h, l) => {
      RECT r; GetWindowRect(h, out r);
      result.AppendFormat("hwnd={0} id={1} vis={2} class={3} rect={4},{5},{6},{7} text={8}\r\n",
        h, GetDlgCtrlID(h), IsWindowVisible(h), ClassOf(h), r.L, r.T, r.R, r.B, TextOf(h));
      return true;
    }, IntPtr.Zero);
    return result.ToString();
  }

}
"@

$p = Get-Process winamp -ErrorAction Stop | Select-Object -First 1
$dialog = [SettingsProbe]::FindDialog([uint32]$p.Id)
if ($dialog -eq [IntPtr]::Zero) { throw "NECloud settings dialog not found" }

if ($TabIndex -ge 0) {
  $tabHwnd = [IntPtr]::Zero
  [SettingsProbe]::EnumChildWindows($dialog, {
    param($h, $l)
    if ([SettingsProbe]::ClassOf($h) -eq "SysTabControl32") {
      $script:tabHwnd = $h
      return $false
    }
    return $true
  }, [IntPtr]::Zero) | Out-Null
  if ($tabHwnd -eq [IntPtr]::Zero) { throw "tab control not found" }
  Write-Output ("tab-hwnd={0} count={1} before={2}" -f $tabHwnd, [SettingsProbe]::TabCount($tabHwnd), [SettingsProbe]::CurrentTab($tabHwnd))
  $previous = [SettingsProbe]::SelectTab($tabHwnd, $TabIndex)
  Write-Output ("setcur previous={0}" -f $previous)
  Start-Sleep -Milliseconds 250
  Write-Output ("tab={0}" -f [SettingsProbe]::CurrentTab($tabHwnd))
}

if ($PageIndex -ge 0) {
  [SettingsProbe]::ShowOnlyPage($dialog, $PageIndex)
  Start-Sleep -Milliseconds 200
  Write-Output ("page={0}" -f $PageIndex)
}

if ($Capture) {
  $full = [IO.Path]::GetFullPath($Capture)
  $dir = [IO.Path]::GetDirectoryName($full)
  if ($dir) { [IO.Directory]::CreateDirectory($dir) | Out-Null }
  $rect = New-Object SettingsProbe+RECT
  [void][SettingsProbe]::GetWindowRect($dialog, [ref]$rect)
  $w = $rect.R - $rect.L
  $h = $rect.B - $rect.T
  $bmp = New-Object System.Drawing.Bitmap $w, $h
  $graphics = [System.Drawing.Graphics]::FromImage($bmp)
  try {
    $graphics.CopyFromScreen($rect.L, $rect.T, 0, 0, $bmp.Size)
    $bmp.Save($full, [System.Drawing.Imaging.ImageFormat]::Png)
  } finally {
    $graphics.Dispose()
    $bmp.Dispose()
  }
  Write-Output "capture=$full"
}

Write-Output ("dialog={0}" -f $dialog)
[SettingsProbe]::ListControls($dialog).TrimEnd() -split "`r`n" | ForEach-Object { Write-Output $_ }
