// Copyright (c) 2026 Splat Renderer contributors.
// SPDX-License-Identifier: MIT

using UnrealBuildTool;
using System.IO;

/**
 * Renderer module. Registers the plugin shader directory and owns the view
 * extension that rasterises splats into the GBuffer (relighting) or the
 * post-process chain (unlit).
 *
 * Loading phase is PostConfigInit so the shader source mapping exists before
 * the global shader map is compiled.
 */
public class SplatRendererCore : ModuleRules
{
	public string PluginRoot =>
		Path.GetFullPath(Path.Combine(ModuleDirectory, "../../"));

	public SplatRendererCore(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = ModuleRules.PCHUsageMode.UseExplicitOrSharedPCHs;

		// UE 5.8/5.9 trimmed the engine shared PCH; the renderer sources predate
		// that and rely on RHI/shader headers being visible. See the PCH header
		// for the details.
		PrivatePCHHeaderFile = "Private/SplatRendererCorePCH.h";

		string EnginePath = Path.GetFullPath(Target.RelativeEnginePath);

		// The splat pass writes into the deferred GBuffer and drives the shadow
		// pipeline, both of which live in private Renderer headers.
		PrivateIncludePaths.AddRange(
			new string[] {
				EnginePath + "Source/Runtime/Renderer/Private/",
				EnginePath + "Source/Runtime/Renderer/Internal/",
				PluginRoot + "Shaders/Shared/"
			}
		);

		PublicDependencyModuleNames.AddRange(
			new string[]
			{
				"Core",
				"ProceduralMeshComponent"
			}
		);

		PrivateDependencyModuleNames.AddRange(
			new string[]
			{
				"CoreUObject",
				"Engine",
				"Slate",
				"SlateCore",
				"GameplayTags",

				"RHI",
				"RenderCore",
				"Renderer",

				"NiagaraCore",
				"Niagara",

				"VectorVM",
				"Projects"
			}
		);
	}
}
