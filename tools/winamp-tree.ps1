param(
  [string]$Find = "",
  [switch]$Expand,
  [switch]$Click,
  [switch]$DoubleClick,
  [switch]$Activate,
  [switch]$Ids,
  [int]$MaxDepth = 4,
  [int]$MaxItems = 600
)

$ErrorActionPreference = "Stop"
Add-Type -TypeDefinition @"
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;

public static class WinampTree {
  public delegate bool EnumProc(IntPtr h, IntPtr l);

  const uint PROCESS_VM_OPERATION = 0x0008;
  const uint PROCESS_VM_READ = 0x0010;
  const uint PROCESS_VM_WRITE = 0x0020;
  const uint PROCESS_QUERY_INFORMATION = 0x0400;
  const uint MEM_COMMIT = 0x1000;
  const uint MEM_RESERVE = 0x2000;
  const uint MEM_RELEASE = 0x8000;
  const uint PAGE_READWRITE = 0x04;

  const uint TV_FIRST = 0x1100;
  const uint TVM_GETNEXTITEM = TV_FIRST + 10;
  const uint TVM_GETITEMW = TV_FIRST + 62;
  const uint TVM_EXPAND = TV_FIRST + 2;
  const uint TVM_SELECTITEM = TV_FIRST + 11;
  const uint TVM_GETITEMRECT = TV_FIRST + 4;
  const uint TVE_EXPAND = 2;
  const uint TVGN_ROOT = 0;
  const uint TVGN_NEXT = 1;
  const uint TVGN_CHILD = 4;
  const uint TVGN_CARET = 9;
  const uint TVIF_TEXT = 0x0001;
  const uint TVIF_PARAM = 0x0004;
  const uint TVIF_HANDLE = 0x0010;
  const int WM_LBUTTONDOWN = 0x0201;
  const int WM_LBUTTONUP = 0x0202;
  const int WM_LBUTTONDBLCLK = 0x0203;

  [StructLayout(LayoutKind.Sequential)]
  public struct TVITEMW32 {
    public uint mask;
    public int hItem;
    public uint state;
    public uint stateMask;
    public int pszText;
    public int cchTextMax;
    public int iImage;
    public int iSelectedImage;
    public int cChildren;
    public int lParam;
    public int iIntegral;
    public uint uStateEx;
    public int hwnd;
    public int iExpandedImage;
    public int iReserved;
  }

  [StructLayout(LayoutKind.Sequential)]
  public struct RECT32 {
    public int L, T, R, B;
  }

  [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc cb, IntPtr l);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetWindowTextW(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassNameW(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint p);
  [DllImport("user32.dll")] public static extern bool EnumChildWindows(IntPtr p, EnumProc cb, IntPtr l);
  [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT32 r);
  [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr h, ref POINT p);
  [DllImport("user32.dll")] public static extern bool GetCursorPos(out POINT p);
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] public static extern void mouse_event(uint flags, uint dx, uint dy, uint data, UIntPtr extra);
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern IntPtr GetAncestor(IntPtr h, uint flags);
  [DllImport("user32.dll")] public static extern IntPtr SetFocus(IntPtr h);
  [DllImport("user32.dll")] public static extern IntPtr SendMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
  [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
  [DllImport("kernel32.dll")] public static extern IntPtr OpenProcess(uint access, bool inherit, uint pid);
  [DllImport("kernel32.dll")] public static extern IntPtr VirtualAllocEx(IntPtr process, IntPtr address, UIntPtr size, uint type, uint protect);
  [DllImport("kernel32.dll")] public static extern bool VirtualFreeEx(IntPtr process, IntPtr address, UIntPtr size, uint type);
  [DllImport("kernel32.dll")] public static extern bool WriteProcessMemory(IntPtr process, IntPtr address, byte[] buffer, UIntPtr size, out UIntPtr written);
  [DllImport("kernel32.dll")] public static extern bool ReadProcessMemory(IntPtr process, IntPtr address, byte[] buffer, UIntPtr size, out UIntPtr read);
  [DllImport("kernel32.dll")] public static extern bool CloseHandle(IntPtr handle);

  [StructLayout(LayoutKind.Sequential)]
  public struct POINT { public int X, Y; }

  public class Node {
    public IntPtr Item;
    public string Text;
    public int Param;
    public int Depth;
    public int L, T, R, B;
  }

  static string ClassOf(IntPtr h) {
    var s = new StringBuilder(128);
    GetClassNameW(h, s, s.Capacity);
    return s.ToString();
  }

  static string TextOf(IntPtr h) {
    var s = new StringBuilder(512);
    GetWindowTextW(h, s, s.Capacity);
    return s.ToString();
  }

  public static IntPtr FindTree(uint pid) {
    IntPtr ml = IntPtr.Zero;
    EnumWindows((h, l) => {
      uint p;
      GetWindowThreadProcessId(h, out p);
      // 5.666 的媒体库外壳是 BaseWindow_RootWnd("媒体库")，
      // Winamp Gen 是它的子窗口，不是顶层窗口。
      if (p == pid && ClassOf(h) == "BaseWindow_RootWnd" &&
          TextOf(h).Contains("媒体库")) {
        ml = h;
        return false;
      }
      return true;
    }, IntPtr.Zero);
    if (ml == IntPtr.Zero) {
      // 某些 5.666 布局下媒体库外壳直接是顶层 "Winamp Gen"，
      // 没有单独的 BaseWindow_RootWnd；两种形态都要支持。
      EnumWindows((h, l) => {
        uint p;
        GetWindowThreadProcessId(h, out p);
        if (p == pid && ClassOf(h) == "Winamp Gen" &&
            TextOf(h).Contains("媒体库")) {
          ml = h;
          return false;
        }
        return true;
      }, IntPtr.Zero);
    }
    if (ml == IntPtr.Zero) return IntPtr.Zero;

    IntPtr tree = IntPtr.Zero;
    EnumChildWindows(ml, (h, l) => {
      if (ClassOf(h) == "SysTreeView32") {
        tree = h;
        return false;
      }
      return true;
    }, IntPtr.Zero);
    return tree;
  }

  public static IntPtr Open(uint pid) {
    return OpenProcess(PROCESS_VM_OPERATION | PROCESS_VM_READ |
                       PROCESS_VM_WRITE | PROCESS_QUERY_INFORMATION,
                       false, pid);
  }

  static Node ReadNode(IntPtr process, IntPtr tree, IntPtr item) {
    IntPtr remote = VirtualAllocEx(process, IntPtr.Zero, (UIntPtr)1024,
                                   MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (remote == IntPtr.Zero) throw new InvalidOperationException("VirtualAllocEx failed");
    try {
      TVITEMW32 tv = new TVITEMW32();
      tv.mask = TVIF_TEXT | TVIF_HANDLE;
      tv.hItem = item.ToInt32();
      tv.pszText = remote.ToInt32() + 128;
      tv.cchTextMax = 256;
      tv.mask |= TVIF_PARAM;

      int size = Marshal.SizeOf(typeof(TVITEMW32));
      byte[] bytes = new byte[size];
      IntPtr local = Marshal.AllocHGlobal(size);
      try {
        Marshal.StructureToPtr(tv, local, false);
        Marshal.Copy(local, bytes, 0, size);
      } finally {
        Marshal.FreeHGlobal(local);
      }
      UIntPtr written;
      if (!WriteProcessMemory(process, remote, bytes, (UIntPtr)size, out written))
        throw new InvalidOperationException("WriteProcessMemory TVITEM failed");
      SendMessageW(tree, TVM_GETITEMW, IntPtr.Zero, remote);

      byte[] text = new byte[512];
      UIntPtr read;
      if (!ReadProcessMemory(process, IntPtr.Add(remote, 128), text, (UIntPtr)text.Length, out read))
        throw new InvalidOperationException("ReadProcessMemory text failed");
      string value = Encoding.Unicode.GetString(text, 0, (int)read).TrimEnd('\0');

      RECT32 rect = new RECT32();
      rect.L = item.ToInt32();
      byte[] rectBytes = new byte[Marshal.SizeOf(typeof(RECT32))];
      IntPtr rectLocal = Marshal.AllocHGlobal(rectBytes.Length);
      try {
        Marshal.StructureToPtr(rect, rectLocal, false);
        Marshal.Copy(rectLocal, rectBytes, 0, rectBytes.Length);
      } finally {
        Marshal.FreeHGlobal(rectLocal);
      }
      IntPtr rectRemote = IntPtr.Add(remote, 768);
      WriteProcessMemory(process, rectRemote, rectBytes, (UIntPtr)rectBytes.Length, out written);
      SendMessageW(tree, TVM_GETITEMRECT, IntPtr.Zero, rectRemote);
      ReadProcessMemory(process, rectRemote, rectBytes, (UIntPtr)rectBytes.Length, out read);
      IntPtr rectBack = Marshal.AllocHGlobal(rectBytes.Length);
      try {
        Marshal.Copy(rectBytes, 0, rectBack, rectBytes.Length);
        rect = (RECT32)Marshal.PtrToStructure(rectBack, typeof(RECT32));
      } finally {
        Marshal.FreeHGlobal(rectBack);
      }

      return new Node {
        Item = item, Text = value, Param = tv.lParam,
        L = rect.L, T = rect.T, R = rect.R, B = rect.B
      };
    } finally {
      VirtualFreeEx(process, remote, UIntPtr.Zero, MEM_RELEASE);
    }
  }

  static IntPtr Next(IntPtr tree, uint code, IntPtr item) {
    return SendMessageW(tree, TVM_GETNEXTITEM, (IntPtr)code, item);
  }

  public static List<Node> List(IntPtr process, IntPtr tree, int maxDepth, int maxItems) {
    var result = new List<Node>();
    Action<IntPtr, int> walk = null;
    walk = (item, depth) => {
      if (item == IntPtr.Zero || result.Count >= maxItems || depth > maxDepth) return;
      Node node = ReadNode(process, tree, item);
      node.Depth = depth;
      result.Add(node);
      if (depth == maxDepth) return;
      IntPtr child = Next(tree, TVGN_CHILD, item);
      while (child != IntPtr.Zero && result.Count < maxItems) {
        walk(child, depth + 1);
        child = Next(tree, TVGN_NEXT, child);
      }
    };

    IntPtr root = Next(tree, TVGN_ROOT, IntPtr.Zero);
    while (root != IntPtr.Zero && result.Count < maxItems) {
      walk(root, 0);
      root = Next(tree, TVGN_NEXT, root);
    }
    return result;
  }

  public static void ExpandItem(IntPtr tree, IntPtr item) {
    SendMessageW(tree, TVM_EXPAND, (IntPtr)TVE_EXPAND, item);
  }

  public static void SelectItem(IntPtr tree, IntPtr item) {
    SendMessageW(tree, TVM_SELECTITEM, (IntPtr)TVGN_CARET, item);
  }

  public static void SendClick(IntPtr process, IntPtr tree, IntPtr item, bool doubleClick) {
    Node node = ReadNode(process, tree, item);
    int x = node.L + Math.Min(48, Math.Max(8, (node.R - node.L) / 2));
    int y = (node.T + node.B) / 2;
    POINT point = new POINT { X = x, Y = y };
    ClientToScreen(tree, ref point);
    POINT original;
    GetCursorPos(out original);
    IntPtr root = GetAncestor(tree, 2); // GA_ROOT
    SetForegroundWindow(root);
    System.Threading.Thread.Sleep(80);
    SetCursorPos(point.X, point.Y);
    System.Threading.Thread.Sleep(60);
    mouse_event(0x0002, 0, 0, 0, UIntPtr.Zero); // LEFTDOWN
    mouse_event(0x0004, 0, 0, 0, UIntPtr.Zero); // LEFTUP
    if (doubleClick) {
      System.Threading.Thread.Sleep(90);
      mouse_event(0x0002, 0, 0, 0, UIntPtr.Zero);
      mouse_event(0x0004, 0, 0, 0, UIntPtr.Zero);
    }
    System.Threading.Thread.Sleep(150);
    SetCursorPos(original.X, original.Y);
  }

  public static void Activate(IntPtr tree, IntPtr item) {
    IntPtr root = GetAncestor(tree, 2);
    SetForegroundWindow(root);
    SelectItem(tree, item);
    SetFocus(tree);
    PostMessageW(tree, 0x0100, (IntPtr)0x0D, (IntPtr)0x001C0001); // WM_KEYDOWN VK_RETURN
    PostMessageW(tree, 0x0101, (IntPtr)0x0D, unchecked((IntPtr)(int)0xC01C0001)); // WM_KEYUP
  }
}
"@

$proc = Get-Process winamp -ErrorAction Stop | Select-Object -First 1
$tree = [WinampTree]::FindTree([uint32]$proc.Id)
if ($tree -eq [IntPtr]::Zero) { throw "Winamp media-library tree not found" }
$process = [WinampTree]::Open([uint32]$proc.Id)
if ($process -eq [IntPtr]::Zero) { throw "OpenProcess failed" }
try {
  if (-not $Find) {
    $nodes = [WinampTree]::List($process, $tree, $MaxDepth, $MaxItems)
    foreach ($node in $nodes) {
      if ($Ids) {
        Write-Output ("{0}depth={1} item=0x{2:X} param={3} rect={4},{5},{6},{7} text={8}" -f `
          ("  " * $node.Depth), $node.Depth, $node.Item.ToInt64(), $node.Param, $node.L, $node.T, $node.R, $node.B, $node.Text)
      } else {
        Write-Output ("{0}depth={1} item=0x{2:X} rect={3},{4},{5},{6} text={7}" -f `
          ("  " * $node.Depth), $node.Depth, $node.Item.ToInt64(), $node.L, $node.T, $node.R, $node.B, $node.Text)
      }
    }
    Write-Output ("count={0} tree=0x{1:X}" -f $nodes.Count, $tree.ToInt64())
    exit 0
  }

  $matches = @([WinampTree]::List($process, $tree, $MaxDepth, $MaxItems) |
    Where-Object { $_.Text -eq $Find })
  if ($matches.Count -eq 0) { throw "tree node not found: $Find" }
  $node = $matches[0]
  Write-Output ("target=0x{0:X} depth={1} text={2} rect={3},{4},{5},{6}" -f `
    $node.Item.ToInt64(), $node.Depth, $node.Text, $node.L, $node.T, $node.R, $node.B)

  if ($Expand) {
    [WinampTree]::ExpandItem($tree, $node.Item)
    Start-Sleep -Milliseconds 150
    Write-Output "expanded"
  }
  if ($Click -or $DoubleClick) {
    [WinampTree]::SendClick($process, $tree, $node.Item, [bool]$DoubleClick)
    Start-Sleep -Milliseconds 300
    Write-Output $(if ($DoubleClick) { "double-clicked" } else { "clicked" })
  }
  if ($Activate) {
    [WinampTree]::Activate($tree, $node.Item)
    Start-Sleep -Milliseconds 500
    Write-Output "activated"
  }
} finally {
  [void][WinampTree]::CloseHandle($process)
}
