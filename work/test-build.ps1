$env:PATH = "D:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\bin\HostX64\x64;D:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja;D:\Program Files\LLVM\bin;$env:PATH"
$env:INCLUDE = "D:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\include;D:\Windows Kits\10\Include\10.0.22621.0\ucrt;D:\Windows Kits\10\Include\10.0.22621.0\um;D:\Windows Kits\10\Include\10.0.22621.0\shared"
$env:LIB = "D:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\MSVC\14.52.37025\lib\x64;D:\Windows Kits\10\Lib\10.0.22621.0\ucrt\x64;D:\Windows Kits\10\Lib\10.0.22621.0\um\x64"
cmake --build work/ben10-native-build-d --target ben10-boot
