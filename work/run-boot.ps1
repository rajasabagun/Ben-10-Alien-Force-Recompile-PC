$p=Start-Process work/ben10-native-build/ben10-boot.exe -WindowStyle Hidden -PassThru -RedirectStandardOutput work/ben10-boot.stdout.log -RedirectStandardError work/ben10-boot.stderr.log
if (-not $p.WaitForExit(12000)) { $p.Kill(); $p.WaitForExit(); 'Boot probe timed out.' }
Get-Content work/ben10-boot.stdout.log -Tail 16
Get-Content work/ben10-boot.stderr.log -Tail 24
"Exit code: $($p.ExitCode)"
