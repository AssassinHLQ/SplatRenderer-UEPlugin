// Copyright (c) 2026 Splat Renderer contributors.
// SPDX-License-Identifier: MIT

using UnrealBuildTool;
using System.IO;

/**
 * Runtime module. Owns the splat asset, component, actor, clipping volumes and
 * the world subsystem that drives the renderer.
 */
public class SplatRenderer : ModuleRules
{
	public SplatRenderer(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = ModuleRules.PCHUsageMode.UseExplicitOrSharedPCHs;

		// UE 5.8/5.9 trimmed the engine shared PCH; see the PCH header.
		PrivatePCHHeaderFile = "Private/SplatRendererPCH.h";

		PublicDependencyModuleNames.AddRange(
			new string[]
			{
				"Core",
				"ProceduralMeshComponent",
				"SplatRendererCore"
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
