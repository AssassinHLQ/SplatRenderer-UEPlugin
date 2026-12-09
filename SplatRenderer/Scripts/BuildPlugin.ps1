param(
    [Parameter(Mandatory = $true)]
    [string]$EngineRoot,

    [string]$OutDir = "",

    [ValidateSet("Win64")]
    [string]$TargetPlatforms = "Win64",

    [switch]$Shipping
)

$ErrorActionPreference = "Stop"

$PluginDir = Split-Path -Parent $PSScriptRoot
$PluginFile = Join-Path $PluginDir "SplatRenderer.uplugin"

if (-not (Test-Path $PluginFile)) {
    throw "SplatRenderer.uplugin not found next to Scripts/ (looked in '$PluginDir')"
}

$Uat = Join-Path $EngineRoot "Engine\Build\BatchFiles\RunUAT.bat"
if (-not (Test-Path $Uat)) {
    throw "RunUAT.bat not found. Pass -EngineRoot pointing at an Unreal Engine install, e.g. D:\GAME\UE_5.9"
}

if ([string]::IsNullOrEmpty($OutDir)) {
    $EngineName = Split-Path -Leaf $EngineRoot
    $OutDir = Join-Path $PluginDir "..\_build\SplatRenderer_$EngineName"
}

$OutDir = [System.IO.Path]::GetFullPath($OutDir)

Write-Host "Engine : $EngineRoot"
Write-Host "Plugin : $PluginFile"
Write-Host "Output : $OutDir"

& $Uat BuildPlugin `
    -Plugin="$PluginFile" `
    -Package="$OutDir" `
    -TargetPlatforms=$TargetPlatforms `
    -Rocket `
    -NoP4

if ($LASTEXITCODE -ne 0) {
    throw "BuildPlugin failed with exit code $LASTEXITCODE"
}

# Stamp the packaged .uplugin with the engine version it was actually built
# against, so the editor does not warn about a plugin built for an older engine.
$VersionFile = Join-Path $EngineRoot "Engine\Build\Build.version"
if (Test-Path $VersionFile) {
    $Version = Get-Content $VersionFile -Raw | ConvertFrom-Json
    $EngineVersion = "$($Version.MajorVersion).$($Version.MinorVersion).$($Version.PatchVersion)"
    $PackagedPlugin = Join-Path $OutDir "SplatRenderer.uplugin"
    if (Test-Path $PackagedPlugin) {
        $Json = Get-Content $PackagedPlugin -Raw | ConvertFrom-Json
        $Json.EngineVersion = $EngineVersion
        $Json | ConvertTo-Json -Depth 10 | Set-Content $PackagedPlugin -Encoding utf8
        Write-Host "Stamped packaged plugin EngineVersion = $EngineVersion"
    }
}

Write-Host ""
Write-Host "Built plugin: $OutDir" -ForegroundColor Green
Write-Host "Copy that folder into <YourProject>/Plugins/ and enable 'Splat Renderer' in the plugin browser."
