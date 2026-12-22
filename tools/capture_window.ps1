param([string]$out, [int]$procId = 0)
# captures only the game's window (PrintWindow with PW_RENDERFULLCONTENT), never the desktop
Add-Type -AssemblyName System.Drawing
Add-Type @"
using System; using System.Runtime.InteropServices;
public class W { [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr dc, uint f);
[DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
public struct RECT { public int L,T,R,B; } }
"@
$p = Get-Process nbastreet -ErrorAction SilentlyContinue | Where-Object { $_.MainWindowHandle -ne 0 } | Where-Object { $procId -eq 0 -or $_.Id -eq $procId } | Select-Object -First 1
if (-not $p) { "no window"; exit 1 }
$r = New-Object W+RECT; [W]::GetClientRect($p.MainWindowHandle, [ref]$r) | Out-Null
$w=$r.R-$r.L; $h=$r.B-$r.T
$bmp = New-Object System.Drawing.Bitmap $w,$h
$g = [System.Drawing.Graphics]::FromImage($bmp); $dc=$g.GetHdc()
[W]::PrintWindow($p.MainWindowHandle, $dc, 3) | Out-Null
$g.ReleaseHdc($dc); $bmp.Save($out)
