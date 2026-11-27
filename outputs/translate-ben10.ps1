param(
    [string]$Dotnet = 'dotnet',
    [string]$Translator
)
$ErrorActionPreference = 'Stop'
function Assert-Success([string]$Step) {
    if ($LASTEXITCODE -ne 0) { throw "$Step failed with exit code $LASTEXITCODE." }
}
Push-Location (Split-Path -Parent $PSScriptRoot)
try {
    $project = 'outputs/ben10-rwteg9.yml'
    $generated = 'work/ben10-recomp'
    if (-not $Translator) {
        $cliProject = 'work/wiicompiled/translator/src/Translator.Cli/Translator.Cli.csproj'
        & $Dotnet build $cliProject -c Release
        Assert-Success 'Translator build'
        $Translator = 'work/wiicompiled/translator/src/Translator.Cli/bin/Release/net8.0/Translator.Cli.dll'
    }
    python outputs/make-function-map.py work/ben10-disc work/ben10-functions.txt
    Assert-Success 'Function map generation'
    & $Dotnet $Translator info --project $project
    Assert-Success 'Manifest validation'
    & $Dotnet $Translator generate-data-init --project $project
    Assert-Success 'Data initializer generation'
    & $Dotnet $Translator translate-recursive 0x8000403c --project $project --output-metadata "$generated/translation.json" --prune-stale
    Assert-Success 'PowerPC translation'
    New-Item -Force -ItemType Directory work/ben10-native | Out-Null
    & $Dotnet $Translator emit-build-shards --project $project --base-metadata "$generated/translation.json" --base-functions-dir "$generated/functions" --native-source-dir work/ben10-native --out "$generated/build_shards"
    Assert-Success 'CMake shard generation'
} finally {
    Pop-Location
}
