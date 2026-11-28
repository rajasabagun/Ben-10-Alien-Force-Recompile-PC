$vs='D:\Program Files\Microsoft Visual Studio\18\Community'
Import-Module "$vs\Common7\Tools\Microsoft.VisualStudio.DevShell.dll"
Enter-VsDevShell -VsInstallPath $vs -SkipAutomaticLocation -DevCmdArguments '-arch=x64 -host_arch=x64' | Out-Null
$nin="$vs\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe"
cmake -S outputs -B work/ben10-native-build-d -G Ninja "-DCMAKE_MAKE_PROGRAM=$nin" -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_BUILD_TYPE= *> work/ben10-native-config.log
if ($LASTEXITCODE -ne 0) { Get-Content work/ben10-native-config.log -Tail 25; exit $LASTEXITCODE }
cmake --build work/ben10-native-build-d --parallel 6 *> work/ben10-native-build-d.log
$code=$LASTEXITCODE
Get-Content work/ben10-native-build-d.log -Tail 25
exit $code

