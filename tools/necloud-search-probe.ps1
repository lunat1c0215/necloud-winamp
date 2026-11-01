param(
  [string]$Text,
  [ValidateSet('song','album','playlist')]
  [string]$Kind,
  [switch]$EnterSearch,
  [switch]$ClickSearchButton,
  [switch]$PhysicalEnter,
  [switch]$Back,
  [switch]$OpenFirst,
  [switch]$DoubleClickFirst,
  [int]$ClickRow = -1,
  [switch]$ScrollToTop,
  [switch]$ScrollToEnd,
  [switch]$LoadAll,
  [int]$SelectRow = -1,
  [int]$ReportRow = -1,
  [int]$ScrollWaitMs = 1500,
  [int]$MaxPages = 20,
  [int]$WaitMs = 500
)

$ErrorActionPreference = 'Stop'

if (-not ('NECloudSearchProbe' -as [type])) {
  Add-Type -TypeDefinition @'
using System;
using System.Text;
using System.Collections.Generic;
using System.Runtime.InteropServices;

public static class NECloudSearchProbe {
  public delegate bool EnumProc(IntPtr h, IntPtr l);
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
  [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }

  [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc cb, IntPtr l);
  [DllImport("user32.dll")] public static extern bool EnumChildWindows(IntPtr p, EnumProc cb, IntPtr l);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetWindowTextW(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr SendMessageW(IntPtr h, uint m, IntPtr w, StringBuilder l);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassNameW(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint p);
  [DllImport("user32.dll")] public static extern IntPtr GetAncestor(IntPtr h, uint flags);
  [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr h, ref POINT p);
  [DllImport("user32.dll")] public static extern bool GetCursorPos(out POINT p);
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] public static extern void mouse_event(uint flags, uint dx, uint dy, uint data, UIntPtr extra);
  [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int cmd);
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
  [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
  [DllImport("user32.dll")] public static extern IntPtr SetFocus(IntPtr h);
  [DllImport("user32.dll")] public static extern bool AttachThreadInput(uint a, uint b, bool attach);
  [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
  [DllImport("user32.dll")] public static extern IntPtr SendMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
  [DllImport("user32.dll")] public static extern int GetDlgCtrlID(IntPtr h);
  [DllImport("kernel32.dll")] public static extern uint GetCurrentThreadId();
  [DllImport("kernel32.dll")] public static extern IntPtr OpenProcess(
      uint access, bool inherit, uint pid);
  [DllImport("kernel32.dll")] public static extern IntPtr VirtualAllocEx(
      IntPtr proc, IntPtr addr, UIntPtr size, uint type, uint protect);
  [DllImport("kernel32.dll")] public static extern bool VirtualFreeEx(
      IntPtr proc, IntPtr addr, UIntPtr size, uint type);
  [DllImport("kernel32.dll")] public static extern bool WriteProcessMemory(
      IntPtr proc, IntPtr addr, byte[] buffer, UIntPtr size, out UIntPtr written);
  [DllImport("kernel32.dll")] public static extern bool ReadProcessMemory(
      IntPtr proc, IntPtr addr, byte[] buffer, UIntPtr size, out UIntPtr read);
  [DllImport("kernel32.dll")] public static extern bool CloseHandle(IntPtr h);

  [StructLayout(LayoutKind.Sequential)]
  public struct LVITEMW {
    public uint mask;
    public int iItem;
    public int iSubItem;
    public uint state;
    public uint stateMask;
    public IntPtr pszText;
    public int cchTextMax;
    public int iImage;
    public IntPtr lParam;
    public int iIndent;
    public int iGroupId;
    public uint cColumns;
    public IntPtr puColumns;
    public IntPtr piColFmt;
    public int iGroup;
  }

  private static byte[] LvItem32(int item, uint stateMask, uint state) {
    byte[] raw = new byte[60];
    BitConverter.GetBytes(0x0001u).CopyTo(raw, 0);   // mask LVIF_TEXT
    BitConverter.GetBytes(item).CopyTo(raw, 4);      // iItem
    BitConverter.GetBytes(0u).CopyTo(raw, 8);        // iSubItem
    BitConverter.GetBytes(state).CopyTo(raw, 12);    // state
    BitConverter.GetBytes(stateMask).CopyTo(raw, 16); // stateMask
    return raw;
  }

  public static string SelectOnlyRow(IntPtr list, int row, uint pid) {
    const uint PROCESS_ALL = 0x1F0FFF;
    const uint MEM_COMMIT_RESERVE = 0x3000;
    const uint PAGE_READWRITE = 0x04;
    const uint MEM_RELEASE = 0x8000;
    IntPtr proc = OpenProcess(PROCESS_ALL, false, pid);
    if (proc == IntPtr.Zero) return "<openprocess failed>";
    IntPtr remote = IntPtr.Zero;
    try {
      const int size = 60; // 目标为 32 位 Winamp
      remote = VirtualAllocEx(proc, IntPtr.Zero, (UIntPtr)size,
          MEM_COMMIT_RESERVE, PAGE_READWRITE);
      if (remote == IntPtr.Zero) return "<virtualalloc failed>";
      byte[] raw;
      UIntPtr written;
      // 先清空整表选择/焦点，再设置目标行。
      raw = LvItem32(-1, 0x0003, 0); // LVIS_SELECTED | LVIS_FOCUSED
      if (!WriteProcessMemory(proc, remote, raw, (UIntPtr)size, out written))
        return "<writeprocessmemory failed>";
      SendMessageW(list, 0x102B, IntPtr.Zero, remote); // LVM_SETITEMSTATE

      raw = LvItem32(row, 0x0003, 0x0003);
      if (!WriteProcessMemory(proc, remote, raw, (UIntPtr)size, out written))
        return "<writeprocessmemory failed>";
      SendMessageW(list, 0x102B, (IntPtr)row, remote);
      return "ok";
    } finally {
      if (remote != IntPtr.Zero)
        VirtualFreeEx(proc, remote, UIntPtr.Zero, MEM_RELEASE);
      CloseHandle(proc);
    }
  }

  public static string RowText(IntPtr list, int row, uint pid, int subItem) {
    const uint PROCESS_ALL = 0x1F0FFF;
    const uint MEM_COMMIT_RESERVE = 0x3000;
    const uint PAGE_READWRITE = 0x04;
    const uint MEM_RELEASE = 0x8000;
    IntPtr proc = OpenProcess(PROCESS_ALL, false, pid);
    if (proc == IntPtr.Zero) return "<openprocess failed>";
    IntPtr remote_item = IntPtr.Zero;
    IntPtr remote_text = IntPtr.Zero;
    try {
      const int item_size = 60; // 32 位 LVITEMW
      remote_item = VirtualAllocEx(proc, IntPtr.Zero,
          (UIntPtr)item_size, MEM_COMMIT_RESERVE, PAGE_READWRITE);
      remote_text = VirtualAllocEx(proc, IntPtr.Zero,
          (UIntPtr)1024, MEM_COMMIT_RESERVE, PAGE_READWRITE);
      if (remote_item == IntPtr.Zero || remote_text == IntPtr.Zero)
        return "<virtualalloc failed>";
      byte[] raw = LvItem32(row, 0, 0);
      BitConverter.GetBytes(subItem).CopyTo(raw, 8);
      BitConverter.GetBytes((uint)remote_text.ToInt64()).CopyTo(raw, 20);
      BitConverter.GetBytes(512).CopyTo(raw, 24);
      UIntPtr written;
      if (!WriteProcessMemory(proc, remote_item, raw, (UIntPtr)item_size,
                              out written))
        return "<writeprocessmemory failed>";
      bool wide = true;
      IntPtr result = SendMessageW(list, 0x1073, (IntPtr)row, remote_item);
      if (result == IntPtr.Zero) {
        wide = false;
        result = SendMessageW(list, 0x102D, (IntPtr)row, remote_item);
      }
      if (result == IntPtr.Zero) return "<getitemtext failed>";
      byte[] text = new byte[1024];
      UIntPtr read;
      if (!ReadProcessMemory(proc, remote_text, text, (UIntPtr)1024, out read))
        return "<readprocessmemory failed>";
      Encoding enc = wide ? Encoding.Unicode : Encoding.GetEncoding(936);
      string value = enc.GetString(text);
      int nul = value.IndexOf('\0');
      return nul >= 0 ? value.Substring(0, nul) : value;
    } finally {
      if (remote_item != IntPtr.Zero)
        VirtualFreeEx(proc, remote_item, UIntPtr.Zero, MEM_RELEASE);
      if (remote_text != IntPtr.Zero)
        VirtualFreeEx(proc, remote_text, UIntPtr.Zero, MEM_RELEASE);
      CloseHandle(proc);
    }
  }

  public static string ClassOf(IntPtr h) {
    var s = new StringBuilder(256);
    GetClassNameW(h, s, 256);
    return s.ToString();
  }

  public static string TextOf(IntPtr h) {
    var s = new StringBuilder(512);
    GetWindowTextW(h, s, 512);
    return s.ToString();
  }

  // GetWindowText 跨进程读控件文本不可靠，EDIT 统一走 WM_GETTEXT。
  public static string EditText(IntPtr h) {
    var s = new StringBuilder(512);
    SendMessageW(h, 0x000D, (IntPtr)512, s);
    return s.ToString();
  }

  public static IntPtr FindMediaLibrary(uint pid) {
    IntPtr result = IntPtr.Zero;
    EnumWindows((h, l) => {
      uint p;
      GetWindowThreadProcessId(h, out p);
      if (p == pid && ClassOf(h) == "BaseWindow_RootWnd" &&
          TextOf(h).Contains("媒体库")) {
        result = h;
        return false;
      }
      return true;
    }, IntPtr.Zero);
    if (result == IntPtr.Zero) {
      EnumWindows((h, l) => {
        uint p;
        GetWindowThreadProcessId(h, out p);
        if (p == pid && ClassOf(h) == "Winamp Gen" &&
            TextOf(h).Contains("媒体库")) {
          result = h;
          return false;
        }
        return true;
      }, IntPtr.Zero);
    }
    return result;
  }

  public static List<IntPtr> Descendants(IntPtr root) {
    var result = new List<IntPtr>();
    EnumChildWindows(root, (h, l) => {
      result.Add(h);
      return true;
    }, IntPtr.Zero);
    return result;
  }

  public static void SetSearchText(IntPtr edit, string text) {
    SendMessageW(edit, 0x00B1, IntPtr.Zero, (IntPtr)(-1)); // EM_SETSEL
    SendMessageW(edit, 0x0303, IntPtr.Zero, IntPtr.Zero);  // WM_CLEAR
    foreach (char ch in text) {
      SendMessageW(edit, 0x0102, (IntPtr)ch, (IntPtr)1);   // WM_CHAR
    }
  }

  public static void PressEnter(IntPtr edit) {
    SendMessageW(edit, 0x0100, (IntPtr)0x0D, (IntPtr)0x001C0001); // WM_KEYDOWN
    SendMessageW(edit, 0x0101, (IntPtr)0x0D, unchecked((IntPtr)(int)0xC01C0001)); // WM_KEYUP
  }

  public static void ClickButton(IntPtr button) {
    SendMessageW(button, 0x00F5, IntPtr.Zero, IntPtr.Zero); // BM_CLICK
  }

  public static void PhysicalEnter(IntPtr edit) {
    IntPtr root = GetAncestor(edit, 2);
    uint foreground_pid;
    uint foreground_thread =
        GetWindowThreadProcessId(GetForegroundWindow(), out foreground_pid);
    uint current = GetCurrentThreadId();
    bool foreground_attached =
        foreground_thread != current &&
        AttachThreadInput(current, foreground_thread, true);
    ShowWindow(root, 5);
    SetForegroundWindow(root);
    RECT rect;
    GetClientRect(edit, out rect);
    POINT point = new POINT {
      X = rect.L + Math.Max(8, (rect.R - rect.L) / 2),
      Y = rect.T + Math.Max(4, (rect.B - rect.T) / 2)
    };
    ClientToScreen(edit, ref point);
    POINT original;
    GetCursorPos(out original);
    SetCursorPos(point.X, point.Y);
    System.Threading.Thread.Sleep(80);
    mouse_event(0x0002, 0, 0, 0, UIntPtr.Zero);
    mouse_event(0x0004, 0, 0, 0, UIntPtr.Zero);
    System.Threading.Thread.Sleep(120);

    uint pid;
    uint target = GetWindowThreadProcessId(edit, out pid);
    bool attached = AttachThreadInput(current, target, true);
    SetFocus(edit);
    System.Threading.Thread.Sleep(100);
    keybd_event(0x0D, 0, 0, UIntPtr.Zero);
    keybd_event(0x0D, 0, 2, UIntPtr.Zero);
    System.Threading.Thread.Sleep(100);
    if (attached) AttachThreadInput(current, target, false);
    if (foreground_attached) {
      AttachThreadInput(current, foreground_thread, false);
    }
    SetCursorPos(original.X, original.Y);
  }

  public static int ClientArea(IntPtr hwnd) {
    RECT rect;
    if (!GetClientRect(hwnd, out rect)) return 0;
    return Math.Max(0, rect.R - rect.L) * Math.Max(0, rect.B - rect.T);
  }

  public static int ListCount(IntPtr list) {
    return (int)SendMessageW(list, 0x1004, IntPtr.Zero, IntPtr.Zero); // LVM_GETITEMCOUNT
  }

  public static int TopIndex(IntPtr list) {
    return (int)SendMessageW(list, 0x1027, IntPtr.Zero, IntPtr.Zero); // LVM_GETTOPINDEX
  }

  public static int SelectedIndex(IntPtr list) {
    return (int)SendMessageW(list, 0x100C, (IntPtr)(-1), (IntPtr)0x0002); // LVNI_SELECTED
  }

  public static void EnsureVisible(IntPtr list, int row) {
    SendMessageW(list, 0x1013, (IntPtr)row, IntPtr.Zero); // LVM_ENSUREVISIBLE
  }

  private static void ClickAtRow(IntPtr list, int row) {
    RECT client;
    GetClientRect(list, out client);
    IntPtr header = SendMessageW(list, 0x101F, IntPtr.Zero, IntPtr.Zero);
    RECT header_rect = new RECT();
    if (header != IntPtr.Zero) GetWindowRect(header, out header_rect);
    int header_height = Math.Max(0, header_rect.B - header_rect.T);
    int spacing = (int)SendMessageW(list, 0x1033, IntPtr.Zero, IntPtr.Zero);
    int row_height = (spacing >> 16) & 0xFFFF;
    if (row_height <= 0) row_height = 34;
    int top = TopIndex(list);
    int visible_row = Math.Max(0, row - top);
    POINT point = new POINT {
      X = Math.Min(client.R - 8, 110),
      Y = Math.Min(client.B - 4,
                   header_height + visible_row * row_height + row_height / 2)
    };
    ClientToScreen(list, ref point);
    POINT original;
    GetCursorPos(out original);
    SetForegroundWindow(GetAncestor(list, 2));
    SetCursorPos(point.X, point.Y);
    System.Threading.Thread.Sleep(90);
    mouse_event(0x0002, 0, 0, 0, UIntPtr.Zero);
    mouse_event(0x0004, 0, 0, 0, UIntPtr.Zero);
    System.Threading.Thread.Sleep(160);
    SetCursorPos(original.X, original.Y);
  }

  public static void ClickRow(IntPtr list, int row) {
    SendMessageW(list, 0x1013, (IntPtr)row, IntPtr.Zero); // LVM_ENSUREVISIBLE
    System.Threading.Thread.Sleep(120);
    ClickAtRow(list, row);
  }

  public static void DoubleClickFirstRow(IntPtr list) {
    RECT client;
    GetClientRect(list, out client);
    IntPtr header = SendMessageW(list, 0x101F, IntPtr.Zero, IntPtr.Zero); // LVM_GETHEADER
    RECT header_rect = new RECT();
    if (header != IntPtr.Zero) GetWindowRect(header, out header_rect);
    int header_height = Math.Max(0, header_rect.B - header_rect.T);
    int spacing = (int)SendMessageW(list, 0x1033, IntPtr.Zero, IntPtr.Zero); // LVM_GETITEMSPACING
    int row_height = (spacing >> 16) & 0xFFFF;
    if (row_height <= 0) row_height = 34;

    POINT point = new POINT {
      X = Math.Min(client.R - 8, 110),
      Y = Math.Min(client.B - 4, header_height + row_height / 2)
    };
    ClientToScreen(list, ref point);
    POINT original;
    GetCursorPos(out original);
    SetForegroundWindow(GetAncestor(list, 2));
    SetCursorPos(point.X, point.Y);
    System.Threading.Thread.Sleep(90);
    mouse_event(0x0002, 0, 0, 0, UIntPtr.Zero);
    mouse_event(0x0004, 0, 0, 0, UIntPtr.Zero);
    System.Threading.Thread.Sleep(90);
    mouse_event(0x0002, 0, 0, 0, UIntPtr.Zero);
    mouse_event(0x0004, 0, 0, 0, UIntPtr.Zero);
    System.Threading.Thread.Sleep(200);
    SetCursorPos(original.X, original.Y);
  }
}
'@
}

$proc = Get-Process winamp -ErrorAction Stop | Select-Object -First 1
$root = [NECloudSearchProbe]::FindMediaLibrary([uint32]$proc.Id)
if ($root -eq [IntPtr]::Zero) { throw 'media library root not found' }

$all = [NECloudSearchProbe]::Descendants($root)
$views = @($all | Where-Object {
  [NECloudSearchProbe]::ClassOf($_) -eq 'NECloud.MLView'
})
$view = $views | Where-Object {
  [NECloudSearchProbe]::IsWindowVisible($_)
} | Sort-Object { [NECloudSearchProbe]::ClientArea($_) } -Descending |
  Select-Object -First 1
if (-not $view -and $views.Count -gt 0) { $view = $views[0] }
if (-not $view) { throw 'NECloud.MLView not found' }

$children = [NECloudSearchProbe]::Descendants($view)
$edit = $children | Where-Object {
  [NECloudSearchProbe]::ClassOf($_) -eq 'Edit'
} | Select-Object -First 1
$list = $children | Where-Object {
  [NECloudSearchProbe]::ClassOf($_) -eq 'SysListView32'
} | Select-Object -First 1
$status = $children | Where-Object {
  [NECloudSearchProbe]::ClassOf($_) -eq 'Static'
} | Select-Object -First 1
$button = $children | Where-Object {
  [NECloudSearchProbe]::ClassOf($_) -eq 'Button' -and
    [NECloudSearchProbe]::GetDlgCtrlID($_) -eq 4
} | Select-Object -First 1
$kind_buttons = @{}
foreach ($item in $children) {
  if ([NECloudSearchProbe]::ClassOf($item) -ne 'Button') { continue }
  $id = [NECloudSearchProbe]::GetDlgCtrlID($item)
  if ($id -ge 5 -and $id -le 7) { $kind_buttons[$id] = $item }
}
$back_button = $children | Where-Object {
  [NECloudSearchProbe]::ClassOf($_) -eq 'Button' -and
    [NECloudSearchProbe]::GetDlgCtrlID($_) -eq 8
} | Select-Object -First 1
if (-not $list) { throw 'SysListView32 not found' }

if ($PSBoundParameters.ContainsKey('Kind')) {
  $kind_id = switch ($Kind) { 'song' { 5 } 'album' { 6 } 'playlist' { 7 } }
  if (-not $kind_buttons.ContainsKey($kind_id)) { throw "kind button $Kind not found" }
  [NECloudSearchProbe]::ClickButton($kind_buttons[$kind_id])
  Start-Sleep -Milliseconds 250
}

if ($PSBoundParameters.ContainsKey('Text')) {
  if (-not $edit) { throw 'search edit not found' }
  [NECloudSearchProbe]::SetSearchText($edit, $Text)
  if ($ClickSearchButton) {
    if (-not $button) { throw 'search button not found' }
    [NECloudSearchProbe]::ClickButton($button)
  } elseif ($PhysicalEnter) {
    [NECloudSearchProbe]::PhysicalEnter($edit)
  } elseif ($EnterSearch) {
    [NECloudSearchProbe]::PressEnter($edit)
  }
  Start-Sleep -Milliseconds $WaitMs
}

if ($Back) {
  if (-not $back_button) { throw 'back button not found' }
  [NECloudSearchProbe]::ClickButton($back_button)
  Start-Sleep -Milliseconds 400
}

if ($OpenFirst) {
  [NECloudSearchProbe]::SendMessageW($list, 0x0100, [IntPtr]0x0D,
    [IntPtr]0x001C0001) | Out-Null
  Start-Sleep -Milliseconds 1800
}

if ($DoubleClickFirst) {
  [NECloudSearchProbe]::DoubleClickFirstRow($list)
}

if ($ClickRow -ge 0) {
  [NECloudSearchProbe]::ClickRow($list, $ClickRow)
}

if ($SelectRow -ge 0) {
  $select_result =
    [NECloudSearchProbe]::SelectOnlyRow($list, $SelectRow, [uint32]$proc.Id)
  Write-Output ("select_result={0}" -f $select_result)
  Start-Sleep -Milliseconds 150
}

if ($ScrollToTop) {
  [NECloudSearchProbe]::EnsureVisible($list, 0)
  Start-Sleep -Milliseconds 300
}

if ($ScrollToEnd) {
  $count = [NECloudSearchProbe]::ListCount($list)
  if ($count -gt 0) {
    [NECloudSearchProbe]::EnsureVisible($list, $count - 1)
  }
  Start-Sleep -Milliseconds $ScrollWaitMs
}

if ($LoadAll) {
  for ($page = 0; $page -lt $MaxPages; ++$page) {
    $before = [NECloudSearchProbe]::ListCount($list)
    if ($before -le 0) { break }
    [NECloudSearchProbe]::EnsureVisible($list, $before - 1)
    Start-Sleep -Milliseconds $ScrollWaitMs
    $after = [NECloudSearchProbe]::ListCount($list)
    $status_text =
      if ($status) { [NECloudSearchProbe]::TextOf($status) } else { '' }
    Write-Output ("page={0} count={1} status='{2}'" -f `
      ($page + 1), $after, $status_text)
    if ($after -le $before) { break }
  }
}

$edit_value = if ($edit) { $edit.ToInt64() } else { 0 }
$button_value = if ($button) { $button.ToInt64() } else { 0 }
$edit_text = if ($edit) { [NECloudSearchProbe]::EditText($edit) } else { '' }
Write-Output ("view=0x{0:X} edit=0x{1:X} button=0x{2:X} list=0x{3:X} text='{4}' count={5} top={6} selected={7} status='{8}'" -f `
  $view.ToInt64(), $edit_value, $button_value, $list.ToInt64(),
  $edit_text,
  [NECloudSearchProbe]::ListCount($list),
  [NECloudSearchProbe]::TopIndex($list),
  [NECloudSearchProbe]::SelectedIndex($list),
  $(if ($status) { [NECloudSearchProbe]::TextOf($status) } else { '' }))
if ($SelectRow -ge 0) {
  Write-Output ("selected_row={0} selected_text='{1}'" -f $SelectRow,
    [NECloudSearchProbe]::RowText($list, $SelectRow, [uint32]$proc.Id, 2))
}
if ($ReportRow -ge 0) {
  Write-Output ("row={0} text='{1}'" -f $ReportRow,
    [NECloudSearchProbe]::RowText($list, $ReportRow, [uint32]$proc.Id, 2))
}
