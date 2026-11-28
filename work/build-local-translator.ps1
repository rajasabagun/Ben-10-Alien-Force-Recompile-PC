$ErrorActionPreference = 'Stop'
$vs = 'D:/Program Files/Microsoft Visual Studio/18/Community'
$csc = "$vs/MSBuild/Current/Bin/Roslyn/csc.exe"
$out = New-Item -Force -ItemType Directory work/translator-cli
$dotnet = "$vs/dotnet/net8.0/runtime/dotnet.exe"
@"
global using System;
global using System.Collections.Generic;
global using System.IO;
global using System.Linq;
global using System.Net.Http;
global using System.Threading;
global using System.Threading.Tasks;
"@ | Set-Content work/ImplicitUsings.cs
$refs = Get-ChildItem work/net8-ref/ref/net8.0 -Filter *.dll
$yaml = Get-Item work/yaml/lib/net8.0/YamlDotNet.dll
$toml = Get-Item work/toml/lib/net8.0/Tomlyn.dll
Copy-Item -LiteralPath $yaml.FullName,$toml.FullName -Destination $out
$generator = Get-Item work/net8-ref/analyzers/dotnet/cs/System.Text.RegularExpressions.Generator.dll
$paths = @('work/wiicompiled/translator/src/Translator.Cli','work/wiicompiled/translator/src/Translator.Core','work/wiicompiled/Launcher/WiiCompiled.Setup.Common')
$sources = Get-ChildItem $paths -File -Recurse -Filter *.cs | Where-Object FullName -NotMatch '\\(obj|bin)\\'
@(
  '/noconfig', '/nostdlib+', '/langversion:12', '/nullable:enable', '/optimize+', '/target:exe',
  ('/out:"' + $out.FullName + '\Translator.Cli.dll"'),
  ('/analyzer:"' + $generator.FullName + '"'),
  (($refs + $yaml + $toml) | ForEach-Object { '/reference:"' + $_.FullName + '"' }),
  ($sources | ForEach-Object { '"' + $_.FullName + '"' }),
  'work/ImplicitUsings.cs'
) | Set-Content work/csc.rsp
& $csc '@work/csc.rsp'
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
'{"runtimeOptions":{"tfm":"net8.0","framework":{"name":"Microsoft.NETCore.App","version":"8.0.0"}}}' | Set-Content work/translator-cli/Translator.Cli.runtimeconfig.json
& $dotnet work/translator-cli/Translator.Cli.dll info --project outputs/ben10-rwteg9.yml
