// Copyright (c) 2026 Splat Renderer contributors.
// SPDX-License-Identifier: MIT
//
// Readers for the compressed splat containers Unreal's importer supports in
// addition to PLY and SOG. Every reader produces splat data in "source space":
// positions as authored, linear scales, normalised (x, y, z, w) rotations and
// RGB/opacity in [0, 1]. Swizzling, unit scaling and gamma are applied later by
// GSplatImporter so all formats go through exactly one conversion path.

#pragma once

#include "CoreMinimal.h"

#if WITH_EDITOR

struct FGaussianSplatData;

namespace SplatFormats
{
	struct FLccOptions
	{
		/** -1 picks the most detailed level that fits in MaxSplats. */
		int32 RequestedLod = -1;
		int32 MaxSplats = 20000000;
	};

	struct FLccResult
	{
		int32 Level = 0;
		int32 LevelCount = 0;
		TArray<int32> LevelSplats;
	};

	/** Niantic Spatial .spz, versions 2 and 3 (gzip). Version 4 (ZSTD) is rejected. */
	bool ReadSpz(const FString& Path, FGaussianSplatData& Out, FString& OutError);

	/** GaussianSplats3D .ksplat, compression modes 0, 1 and 2. */
	bool ReadKsplat(const FString& Path, FGaussianSplatData& Out, FString& OutError);

	/** Lixel CyberColor .lcc (v1) and .lcc2 bundles. Path points at the meta file. */
	bool ReadLcc(const FString& Path, const FLccOptions& Options, FLccResult& OutInfo, FGaussianSplatData& Out, FString& OutError);

	/**
	 * SuperSplat .ssproj project archive. Extracts one resource PLY to a temp file
	 * so the regular PLY importer can consume it; OutPlyPath is only valid when
	 * this returns true and the caller owns deleting it.
	 */
	/** Reads the project manifest and reports how many splat resources it holds. */
	bool PeekSsproj(const FString& Path, int32& OutResourceCount, FString& OutError);

	bool ExtractSsprojResource(
		const FString& Path,
		int32 ResourceIndex,
		FString& OutPlyPath,
		int32& OutResourceCount,
		FString& OutError);
}

#endif // WITH_EDITOR
