# Run with the Chatterino+ dock visible in the main OBS window, after resizing stops.
$ErrorActionPreference='Stop'
Add-Type -AssemblyName UIAutomationClient,UIAutomationTypes
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class DockGeometry {
  delegate bool EnumProc(IntPtr hwnd, IntPtr param);
  [DllImport("user32.dll")] static extern bool EnumChildWindows(IntPtr parent, EnumProc callback, IntPtr param);
  [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr hwnd, out uint pid);
  [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr hwnd);
  [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr hwnd, int id);
  [DllImport("user32.dll")] public static extern IntPtr GetParent(IntPtr hwnd);
  [DllImport("user32.dll")] public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr context);
  public static IntPtr FindChat(IntPtr obs, uint[] chatPids) {
    IntPtr result = IntPtr.Zero;
    EnumChildWindows(obs, (hwnd, param) => {
      uint pid;
      GetWindowThreadProcessId(hwnd, out pid);
      if (Array.IndexOf(chatPids, pid) < 0 || !IsWindowVisible(hwnd)) return true;
      result = hwnd;
      return false;
    }, IntPtr.Zero);
    return result;
  }
}
'@

$obs=Get-Process obs64 | Select-Object -First 1
if($obs.MainWindowHandle -eq [IntPtr]::Zero){throw 'OBS has no main window.'}
$hwnd=[DockGeometry]::FindChat($obs.MainWindowHandle,[uint32[]](Get-Process chatterino).Id)
if($hwnd -eq [IntPtr]::Zero){throw 'No visible Chatterino window under OBS.'}
$old=[DockGeometry]::SetThreadDpiAwarenessContext([IntPtr](-4))
try {
  # Win32 client rectangles can match even when Qt lays out controls beyond the right edge.
  $parent=[DockGeometry]::GetParent($hwnd)
  $chat=[System.Windows.Automation.AutomationElement]::FromHandle($hwnd)
  $view=[System.Windows.Automation.AutomationElement]::FromHandle($parent).Current.BoundingRectangle
  $layout=$chat.Current.BoundingRectangle
  if($chat.Current.FrameworkId -ne 'Qt' -or $layout.IsEmpty -or $view.IsEmpty){throw 'Qt layout or viewport unavailable.'}
  "Viewport: $($view.Width)x$($view.Height); Qt: $($layout.Width)x$($layout.Height)"
  foreach($edge in 'Left','Top','Right','Bottom'){
    $delta=$layout.$edge-$view.$edge
    if([Math]::Abs($delta) -gt 2){throw "Qt $edge edge differs from the viewport by $delta px."}
  }
  $toggle=[DockGeometry]::GetDlgItem($parent,104)
  if([DockGeometry]::IsWindowVisible($toggle)){
    $button=[System.Windows.Automation.AutomationElement]::FromHandle($toggle).Current.BoundingRectangle
    $groups=$chat.FindAll([System.Windows.Automation.TreeScope]::Children,[System.Windows.Automation.Condition]::TrueCondition)
    foreach($group in $groups){
      $bounds=$group.Current.BoundingRectangle
      if($bounds.Left -gt $layout.Left+$layout.Width/2 -and $button.IntersectsWith($bounds)){
        throw 'Compact toggle overlaps a control on the right of the chat title bar.'
      }
    }
  }
  'PASS: Qt layout fits the dock.'
} finally {
  [void][DockGeometry]::SetThreadDpiAwarenessContext($old)
}
