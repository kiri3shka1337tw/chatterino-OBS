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
  [StructLayout(LayoutKind.Sequential)] struct POINT { public int x,y; }
  [DllImport("user32.dll")] static extern bool ScreenToClient(IntPtr hwnd,ref POINT p);
  [DllImport("user32.dll")] static extern IntPtr ChildWindowFromPointEx(IntPtr hwnd,POINT p,uint skip);
  public static IntPtr At(IntPtr viewport,int x,int y) {
    var p=new POINT{x=x,y=y};
    if(!ScreenToClient(viewport,ref p)) throw new Exception("Cannot map chat point.");
    return ChildWindowFromPointEx(viewport,p,7);
  }
  [DllImport("user32.dll")] public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr context);
  [StructLayout(LayoutKind.Sequential)] struct MINMAXINFO {
    public int reservedX, reservedY, maxW, maxH, maxX, maxY, minTrackW, minTrackH, maxTrackW, maxTrackH;
  }
  [DllImport("user32.dll")] static extern IntPtr SendMessageTimeoutW(IntPtr hwnd, uint msg,
    IntPtr wp, ref MINMAXINFO info, uint flags, uint timeout, out IntPtr result);
  public static int ContainerMinWidth(IntPtr viewport) {
    IntPtr container=GetParent(GetParent(viewport)), result;
    var info=new MINMAXINFO();
    if(container==IntPtr.Zero ||
       SendMessageTimeoutW(container,0x24,IntPtr.Zero,ref info,2,500,out result)==IntPtr.Zero ||
       info.minTrackH<=0) throw new Exception("Cannot read the dock container's WM_GETMINMAXINFO.");
    return info.minTrackW;
  }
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
  $minWidth=[DockGeometry]::ContainerMinWidth($parent)
  if($minWidth -gt 0){throw "The dock container still requires a width of $minWidth px."}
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
  $title=[DockGeometry]::GetDlgItem($parent,105)
  $buttons=[DockGeometry]::GetDlgItem($parent,106)
  $groups=$chat.FindAll([System.Windows.Automation.TreeScope]::Children,[System.Windows.Automation.Condition]::TrueCondition)
  $row=@($groups | ForEach-Object {$_.Current} | Where-Object {
    [Math]::Abs($_.BoundingRectangle.Top-$layout.Top) -le 2 -and $_.BoundingRectangle.Width -gt 0
  } | Sort-Object {$_.BoundingRectangle.Left})
  $actions=@($row | Where-Object ClassName -eq 'chatterino::Button')
  if($actions.Count -lt 3){throw 'Cannot identify the three Chatterino+ window buttons.'}
  $systemLeft=$actions[-3].BoundingRectangle.Left
  foreach($group in $row){
    $b=$group.BoundingRectangle
    $x=($b.Left+$b.Right)/2
    $y=($b.Top+$b.Bottom)/2
    if($x -ge $view.Right){continue}
    $hit=[DockGeometry]::At($parent,$x,$y)
    if($b.Left -ge $systemLeft){
      if($buttons -eq [IntPtr]::Zero -or $hit -notin @($buttons,$toggle)){throw 'An embedded window button is exposed.'}
    } elseif($group.ClassName -eq 'chatterino::BaseWidget'){
      if($title -eq [IntPtr]::Zero -or $hit -ne $title){throw 'The Chatterino+ window title is exposed.'}
    } elseif($hit -ne $hwnd){throw 'A chat control in the title bar is covered.'}
  }
  if([DockGeometry]::IsWindowVisible($toggle)){
    $b=[System.Windows.Automation.AutomationElement]::FromHandle($toggle).Current.BoundingRectangle
    if($b.Left -lt $systemLeft-2 -or [DockGeometry]::At($parent,($b.Left+$b.Right)/2,($b.Top+$b.Bottom)/2) -ne $toggle){
      throw 'The compact toggle is blocked or covers a chat control.'
    }
  }
  'PASS: Qt layout fits the dock and title bar hit targets match.'
} finally {
  [void][DockGeometry]::SetThreadDpiAwarenessContext($old)
}
