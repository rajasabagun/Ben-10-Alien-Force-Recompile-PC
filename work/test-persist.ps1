Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class Ben10Key {
 [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint msg, UIntPtr key, IntPtr flags);
 [DllImport("user32.dll")] public static extern void keybd_event(byte key, byte scan, uint flags, UIntPtr extra);
}
"@
$p=Start-Process work/ben10-native-build-d/ben10-boot.exe -ArgumentList '--run-gx','outputs/aurora-probe/ben10-aurora.dll','work/ben10-save-restart-test' -PassThru -RedirectStandardError work/ben10-persist-create.log
try {
 $deadline=(Get-Date).AddSeconds(125)
 while((Get-Date) -lt $deadline -and !$p.HasExited -and !(Select-String -Quiet -SimpleMatch 'Queued first GX EFB texture copy' work/ben10-persist-create.log)){Start-Sleep -Milliseconds 250}
 if(!$p.HasExited){
 $p.Refresh()
 (New-Object -ComObject WScript.Shell).AppActivate($p.Id)
 & work/capture-preview.ps1 work/profile-create-before.png
 foreach($key in @(13,13,38,13)){
 [Ben10Key]::PostMessage($p.MainWindowHandle,256,[UIntPtr]::new($key),[IntPtr]::new(1 + (@{13=28;38=72}[$key] -shl 16)))
 Start-Sleep -Milliseconds 400
 [Ben10Key]::PostMessage($p.MainWindowHandle,257,[UIntPtr]::new($key),[IntPtr]::new(-1073741823 + (@{13=28;38=72}[$key] -shl 16)))
 Start-Sleep -Milliseconds 650
 }
 Start-Sleep -Seconds 6
 & work/capture-preview.ps1 work/profile-create-after.png
 $p.CloseMainWindow()
 }
} finally { if(!$p.WaitForExit(5000)){$p.Kill();$p.WaitForExit()}; "exit=$($p.ExitCode)" }
Select-String -Path work/ben10-persist-create.log -Pattern 'Keyboard Wii|Boot stopped|display copy' | Select-Object -Last 16




















