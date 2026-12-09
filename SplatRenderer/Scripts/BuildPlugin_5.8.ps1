# Builds the plugin against Unreal Engine 5.8.
# Override the engine location if it is not installed at the default path.
param(
    [string]$EngineRoot = "D:/GAME/UE_5.8",
    [string]$OutDir = ""
)

& (Join-Path $PSScriptRoot "BuildPlugin.ps1") -EngineRoot $EngineRoot -OutDir $OutDir
