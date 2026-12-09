// Copyright (c) 2026 Splat Renderer contributors.
// SPDX-License-Identifier: MIT

using UnrealBuildTool;
using System.IO;

/**
 * Editor module. Asset factories, import/export windows, and the SOG importer
 * (meta.json + lossless WebP property images, decoded by the in-tree WebPLite
 * decoder so no third party image library is required).
 */
public class SplatRendererEditor : ModuleRules
{
	public SplatRendererEditor(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = ModuleRules.PCHUsageMode.UseExplicitOrSharedPCHs;

		// UE 5.8/5.9 trimmed the engine shared PCH; see the PCH header.
		PrivatePCHHeaderFile = "Private/SplatRendererEditorPCH.h";

		PrivateIncludePaths.Add(Path.Combine(ModuleDirectory, "../ThirdParty/happly"));

		PublicDependencyModuleNames.Add("SplatRenderer");

		// FZipArchiveReader moved from Core to the FileUtilities module; probe for
		// it so the same source builds on 5.8 and 5.9.
		string EngineDir = Path.GetFullPath(Target.RelativeEnginePath);
		bool bHasFileUtilities = Directory.Exists(Path.Combine(EngineDir, "Source/Developer/FileUtilities"));
		if (bHasFileUtilities)
		{
			PrivateDependencyModuleNames.Add("FileUtilities");
		}

		PrivateDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"CoreUObject",

			"AppFramework",

			"Engine",
			"UnrealEd",
			"EditorSubsystem",
			"ApplicationCore",
			"InputCore",

			"Slate",
			"SlateCore",
			"ToolWidgets",
			"ToolMenus",
			"ContentBrowser",

			// meta.json parsing
			"Json",
			"zlib",
			"JsonUtilities",

			"SplatRendererCore",
			"SplatRenderer",
		});

		bUseRTTI = true;
	}
}
