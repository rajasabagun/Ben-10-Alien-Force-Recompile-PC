$vs='D:\Program Files\Microsoft Visual Studio\18\Community'
Import-Module "$vs\Common7\Tools\Microsoft.VisualStudio.DevShell.dll"
Enter-VsDevShell -VsInstallPath $vs -SkipAutomaticLocation -DevCmdArguments '-arch=x64 -host_arch=x64' | Out-Null
$nin="$vs\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe"
$localDeps = @(Get-ChildItem work/ben10-aurora-build/_deps -Directory -Filter '*-src' | ForEach-Object {
    $name = $_.Name.Substring(0, $_.Name.Length - 4).ToUpperInvariant()
    "-DFETCHCONTENT_SOURCE_DIR_$name=$($_.FullName)"
})
cmake @localDeps -S work/wiicompiled/aurora-main -B work/ben10-aurora-build-d -G Ninja "-DCMAKE_MAKE_PROGRAM=$nin" -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_BUILD_TYPE=Release -DAURORA_ENABLE_DVD=OFF -DAURORA_ENABLE_CARD=OFF -DAURORA_ENABLE_THP=OFF -DAURORA_ENABLE_EXAMPLES=OFF -DAURORA_ENABLE_TESTS=OFF -DAURORA_SDL3_LIBUSB=OFF -DAURORA_TARGET_RVL=OFF -DAURORA_DAWN_PROVIDER=package -DCMAKE_CXX_FLAGS=-DNOMINMAX "-DCMAKE_PROJECT_aurora_INCLUDE=$((Resolve-Path outputs/aurora-probe.cmake).Path)" "-DBEN10_PROBE_SOURCE=$((Resolve-Path outputs/ben10-aurora-probe.cpp).Path)" *> work/ben10-aurora-config.log
if ($LASTEXITCODE -ne 0) { Get-Content work/ben10-aurora-config.log -Tail 36; exit $LASTEXITCODE }
cmake --build work/ben10-aurora-build-d --target ben10-aurora-probe ben10-aurora --parallel 8 *> work/ben10-aurora-build-d.log
$code=$LASTEXITCODE
Get-Content work/ben10-aurora-build-d.log -Tail 25
exit $code





