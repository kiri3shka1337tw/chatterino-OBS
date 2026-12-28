# During the interval, switch to OBS and single-click the embedded chat without opening Settings.
param(
  [ValidateSet('chat','obs')][string]$Expected='chat',
  [ValidateRange(1,30)][int]$Seconds=20
)

$ErrorActionPreference='Stop'
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class FocusRegressionProbe {
  [StructLayout(LayoutKind.Sequential)] public struct RECT {
    public int left, top, right, bottom;
  }
  [StructLayout(LayoutKind.Sequential)] public struct GUITHREADINFO {
    public uint cbSize, flags;
    public IntPtr hwndActive, hwndFocus, hwndCapture, hwndMenuOwner, hwndMoveSize, hwndCaret;
    public RECT rcCaret;
  }
  public delegate bool EnumProc(IntPtr hwnd, IntPtr lParam);
  [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr hwnd, out uint processId);
  [DllImport("user32.dll")] public static extern bool GetGUIThreadInfo(uint threadId, ref GUITHREADINFO info);
  [DllImport("user32.dll")] public static extern bool EnumChildWindows(IntPtr parent, EnumProc callback, IntPtr lParam);
  [DllImport("user32.dll")] public static extern bool IsChild(IntPtr parent, IntPtr child);
  public static IntPtr FindOwnedChild(IntPtr parent, uint[] processIds) {
    IntPtr found=IntPtr.Zero;
    EnumChildWindows(parent, (hwnd, lParam) => {
      uint owner;
      GetWindowThreadProcessId(hwnd, out owner);
      if(Array.IndexOf(processIds,owner)>=0) { found=hwnd; return false; }
      return true;
    }, IntPtr.Zero);
    return found;
  }
}
'@

$chatPids=[uint32[]](Get-Process -Name chatterino -ErrorAction Stop).Id
$obs=Get-Process -Name obs64 -ErrorAction Stop | Select-Object -First 1
$chatWindow=[FocusRegressionProbe]::FindOwnedChild($obs.MainWindowHandle,$chatPids)
if(!$chatWindow){throw 'Could not find the embedded Chatterino window under OBS.'}
[uint32]$chatPid=0
[void][FocusRegressionProbe]::GetWindowThreadProcessId($chatWindow,[ref]$chatPid)
$expectedPid=if($Expected -eq 'chat'){$chatPid}else{$obs.Id}
$deadline=(Get-Date).AddSeconds($Seconds)
$last='OBS did not become foreground.'
$obsSeen=$false
while((Get-Date) -lt $deadline){
  $foreground=[FocusRegressionProbe]::GetForegroundWindow()
  [uint32]$foregroundPid=0
  [void][FocusRegressionProbe]::GetWindowThreadProcessId($foreground,[ref]$foregroundPid)
  if($foregroundPid -eq $obs.Id){
    $obsSeen=$true
    $info=New-Object 'FocusRegressionProbe+GUITHREADINFO'
    $info.cbSize=[Runtime.InteropServices.Marshal]::SizeOf([type]'FocusRegressionProbe+GUITHREADINFO')
    if([FocusRegressionProbe]::GetGUIThreadInfo(0,[ref]$info) -and $info.hwndFocus){
      [uint32]$focusPid=0
      [void][FocusRegressionProbe]::GetWindowThreadProcessId($info.hwndFocus,[ref]$focusPid)
      $actual=Get-Process -Id $focusPid -ErrorAction SilentlyContinue
      $actualName=if($actual){$actual.ProcessName}else{'unknown'}
      $last="$actualName PID $focusPid, focus HWND 0x$($info.hwndFocus.ToInt64().ToString('X'))"
      $matchesExpected=if($Expected -eq 'chat'){
        $info.hwndFocus -eq $chatWindow -or [FocusRegressionProbe]::IsChild($chatWindow,$info.hwndFocus)
      }else{$focusPid -eq $expectedPid}
      if($matchesExpected){"PASS: focus is in $Expected window.";exit 0}
    }
  }
  Start-Sleep -Milliseconds 100
}
if(!$obsSeen){'INCONCLUSIVE: OBS never became foreground during the check.';exit 2}
throw "FAIL: expected focus in $Expected PID $expectedPid; last observed $last."
