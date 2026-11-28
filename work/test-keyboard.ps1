Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class Ben10Key {
 [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint msg, UIntPtr key, IntPtr flags);
 [DllImport("user32.dll")] public static extern void keybd_event(byte key, byte scan, uint flags, UIntPtr extra);
}
"@
$p=Start-Process work/ben10-native-build/ben10-boot.exe -ArgumentList '--run-gx','work/ben10-aurora-build/ben10-aurora.dll','work/ben10-aurora-cache' -PassThru -RedirectStandardError work/ben10-keyboard.log
try {
 $deadline=(Get-Date).AddSeconds(40)
 while((Get-Date) -lt $deadline -and !$p.HasExited -and !(Select-String -Quiet -SimpleMatch 'display copy 60' work/ben10-keyboard.log)){Start-Sleep -Milliseconds 250}
 if(!$p.HasExited){
 $p.Refresh()
 (New-Object -ComObject WScript.Shell).AppActivate($p.Id)
 foreach($key in @(13,32,50)){
 [Ben10Key]::PostMessage($p.MainWindowHandle,256,[UIntPtr]::new($key),[IntPtr]::new(1 + (@{13=28;32=57;50=3}[$key] -shl 16)))
 Start-Sleep -Milliseconds 400
 [Ben10Key]::PostMessage($p.MainWindowHandle,257,[UIntPtr]::new($key),[IntPtr]::new(-1073741823 + (@{13=28;32=57;50=3}[$key] -shl 16)))
 Start-Sleep -Milliseconds 650
 }
 Start-Sleep -Seconds 3
 $p.CloseMainWindow()
 }
} finally { if(!$p.WaitForExit(5000)){$p.Kill();$p.WaitForExit()}; "exit=$($p.ExitCode)" }
Select-String -Path work/ben10-keyboard.log -Pattern 'Keyboard Wii|Boot stopped|display copy' | Select-Object -Last 16


