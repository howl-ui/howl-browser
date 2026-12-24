# Drives the browser's native windows for the tests. Reads one JSON request per line, answers with one line.
$ErrorActionPreference = 'Stop'
Add-Type -TypeDefinition @'
using System; using System.Collections.Generic; using System.IO; using System.Runtime.InteropServices; using System.Text; using System.Threading;
public static class Native {
  delegate bool EnumProc(IntPtr h, IntPtr p);
  [DllImport("user32")] static extern bool EnumWindows(EnumProc f, IntPtr p);
  [DllImport("user32")] static extern bool EnumChildWindows(IntPtr h, EnumProc f, IntPtr p);
  [DllImport("user32", CharSet=CharSet.Unicode)] static extern int GetClassNameW(IntPtr h, StringBuilder s, int n);
  [DllImport("user32", CharSet=CharSet.Unicode)] static extern int GetWindowTextW(IntPtr h, StringBuilder s, int n);
  [DllImport("user32")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  [DllImport("user32", CharSet=CharSet.Unicode)] static extern IntPtr SendMessageW(IntPtr h, uint m, IntPtr w, string l);
  [DllImport("user32")] static extern IntPtr SendMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
  [DllImport("user32")] static extern bool PostMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
  [DllImport("user32")] static extern bool GetWindowDisplayAffinity(IntPtr h, out uint a);
  [DllImport("user32")] static extern bool OpenClipboard(IntPtr h);
  [DllImport("user32")] static extern bool CloseClipboard();
  [DllImport("user32")] static extern bool EmptyClipboard();
  [DllImport("user32")] static extern IntPtr GetClipboardData(uint f);
  [DllImport("user32")] static extern IntPtr SetClipboardData(uint f, IntPtr h);
  [DllImport("user32", CharSet=CharSet.Unicode)] static extern uint RegisterClipboardFormatW(string s);
  [DllImport("user32")] static extern bool IsClipboardFormatAvailable(uint f);
  [DllImport("kernel32")] static extern IntPtr GlobalLock(IntPtr h);
  [DllImport("kernel32")] static extern bool GlobalUnlock(IntPtr h);
  [DllImport("dbghelp")] static extern bool MiniDumpWriteDump(IntPtr p, uint pid, IntPtr f, uint t, IntPtr a, IntPtr b, IntPtr c);
  static List<IntPtr> Find(uint pid, string cls) {
    var found = new List<IntPtr>();
    EnumWindows((h, p) => { uint q; GetWindowThreadProcessId(h, out q); var s = new StringBuilder(128); GetClassNameW(h, s, 128);
      if (q == pid && s.ToString() == cls) found.Add(h); return true; }, IntPtr.Zero);
    return found;
  }
  static List<IntPtr> Children(IntPtr w, string cls) {
    var found = new List<IntPtr>();
    EnumChildWindows(w, (h, p) => { var s = new StringBuilder(128); GetClassNameW(h, s, 128); if (s.ToString().ToLower() == cls) found.Add(h); return true; }, IntPtr.Zero);
    return found;
  }
  public static string Title(uint pid) { var w = Find(pid, "HowlBrowserPassword"); if (w.Count == 0) return ""; var s = new StringBuilder(256); GetWindowTextW(w[0], s, 256); return s.ToString(); }
  public static bool Fill(uint pid, string[] texts, int button) {
    var w = Find(pid, "HowlBrowserPassword"); if (w.Count == 0) return false;
    var edits = Children(w[0], "edit");
    for (int i = 0; i < texts.Length; i++) SendMessageW(edits[i], 0x000C, IntPtr.Zero, texts[i]);
    PostMessageW(w[0], 0x0111, (IntPtr)button, IntPtr.Zero); return true;
  }
  [DllImport("user32")] static extern bool IsWindowVisible(IntPtr h);
  [DllImport("user32")] static extern IntPtr GetDlgItem(IntPtr h, int id);
  // The common file dialog: puts a path into its name field and presses the default button.
  public static bool FileDialog(uint pid, string path) {
    foreach (var w in Find(pid, "#32770")) {
      if (!IsWindowVisible(w)) continue;
      foreach (var e in Children(w, "edit")) { if (!IsWindowVisible(e)) continue; SendMessageW(e, 0x000C, IntPtr.Zero, path); PostMessageW(w, 0x0111, (IntPtr)1, IntPtr.Zero); return true; }
    }
    return false;
  }
  public static uint Affinity(uint pid, string cls) { uint a = 99; foreach (var h in Find(pid, cls)) GetWindowDisplayAffinity(h, out a); return a; }
  public static bool Tell(uint pid, uint m, int w) { var h = Find(pid, "HowlBrowserMessages"); if (h.Count == 0) return false; SendMessageW(h[0], m, (IntPtr)w, IntPtr.Zero); return true; }
  static bool Open() { for (int i = 0; i < 40; i++) { if (OpenClipboard(IntPtr.Zero)) return true; Thread.Sleep(25); } return false; }
  public static string Clipboard() { if (!Open()) return "busy"; try { var h = GetClipboardData(13); if (h == IntPtr.Zero) return ""; var p = GlobalLock(h); var s = Marshal.PtrToStringUni(p); GlobalUnlock(h); return s; } finally { CloseClipboard(); } }
  [DllImport("user32")] static extern int CountClipboardFormats();
  public static bool Replaceable() { return CountClipboardFormats() == 0 || IsClipboardFormatAvailable(13); } // text can be put back, a picture cannot
  public static bool Excluded() { foreach (var n in new[]{"ExcludeClipboardContentFromMonitorProcessing","CanIncludeInClipboardHistory","CanUploadToCloudClipboard"}) if (!IsClipboardFormatAvailable(RegisterClipboardFormatW(n))) return false; return true; }
  public static void SetClipboard(string s) { if (!Open()) return; EmptyClipboard(); if (s.Length > 0) SetClipboardData(13, Marshal.StringToHGlobalUni(s)); CloseClipboard(); }
  public static bool Dump(int pid, string path, bool full) { using (var p = System.Diagnostics.Process.GetProcessById(pid)) using (var f = File.Create(path)) return MiniDumpWriteDump(p.Handle, (uint)pid, f.SafeFileHandle.DangerousGetHandle(), full ? 2u : 0u, IntPtr.Zero, IntPtr.Zero, IntPtr.Zero); }
}
'@
[Console]::InputEncoding = [Console]::OutputEncoding = New-Object System.Text.UTF8Encoding $false
[Console]::Out.WriteLine('"ready"')
while ($null -ne ($line = [Console]::In.ReadLine())) {
  $r = $line | ConvertFrom-Json
  try {
    $answer = switch ($r.do) {
      'title' { [Native]::Title($r.pid) }
      'fill' { [Native]::Fill($r.pid, [string[]]@($r.texts), $r.button) }
      'affinity' { [Native]::Affinity($r.pid, $r.class) }
      'file' { [Native]::FileDialog($r.pid, $r.path) }
      'tell' { [Native]::Tell($r.pid, $r.message, $r.wparam) }
      'clipboard' { [Native]::Clipboard() }
      'replaceable' { [Native]::Replaceable() }
      'excluded' { [Native]::Excluded() }
      'setClipboard' { [Native]::SetClipboard($r.text); $true }
      'dump' { [Native]::Dump($r.pid, $r.path, $r.full) }
    }
    [Console]::Out.WriteLine((ConvertTo-Json $answer -Compress))
  } catch { [Console]::Out.WriteLine((ConvertTo-Json @{ error = "$_" } -Compress)) }
}
