param([string]$ImagePath)
Add-Type -AssemblyName System.Drawing
Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class Ben10Capture {
 [StructLayout(LayoutKind.Sequential)] public struct Rect {public int Left, Top, Right, Bottom;}
 [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out Rect rect);
 [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr dc, uint flags);
}
"@
$p=Get-Process ben10-boot | Where-Object MainWindowTitle -eq 'Ben 10: Alien Force' | Select-Object -First 1
if (!$p) { exit 1 }
$rect=[Ben10Capture+Rect]::new()
if (![Ben10Capture]::GetWindowRect($p.MainWindowHandle,[ref]$rect)) { exit 1 }
$b=[Drawing.Bitmap]::new(($rect.Right-$rect.Left),($rect.Bottom-$rect.Top))
$g=[Drawing.Graphics]::FromImage($b)
try {
 $dc=$g.GetHdc(); try { if(![Ben10Capture]::PrintWindow($p.MainWindowHandle,$dc,2)){exit 2} } finally {$g.ReleaseHdc($dc)}
 $b.Save([IO.Path]::GetFullPath($ImagePath),[Drawing.Imaging.ImageFormat]::Png)
} finally {$g.Dispose();$b.Dispose()}

