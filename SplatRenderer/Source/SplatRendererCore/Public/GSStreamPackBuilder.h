// Copyright (c) 2026 Splat Renderer contributors.
// SPDX-License-Identifier: MIT
//
// Builds a GSP stream pack from imported splat data.

#pragma once

#include "CoreMinimal.h"

struct FGaussianSplatData;

namespace SplatStream
{
	struct FBuildSettings
	{
		/** Splats per chunk. Larger chunks mean fewer draw calls but coarser
		 *  streaming granularity. 64k is a good default for desktop. */
		int32 TargetNodeSplats = 65536;

		/** Number of decimation steps per chunk (1, 1/2, 1/4, ...). */
		int32 MaxLods = 5;

		/** Stop adding LOD steps once a step would go below this count. */
		int32 MinLodSplats = 2048;

		/** Maximum octree depth below the root grid. */
		int32 MaxDepth = 8;

		/** Drop splats that are effectively invisible (alpha < 1/255). */
		bool bDropTransparent = true;
	};

	struct FBuildStats
	{
		int32 NodeCount = 0;
		int64 SourceSplats = 0;
		int64 KeptSplats = 0;
		int64 StoredSplats = 0;
		int64 FileBytes = 0;
		double Seconds = 0.0;
	};

	/**
	 * Writes Source to OutputPath as a GSP pack. Returns false and fills
	 * OutError on failure. Peak memory is roughly 12 bytes per source splat on
	 * top of the source data itself.
	 */
	SPLATRENDERERCORE_API bool BuildPack(
		const FGaussianSplatData& Source,
		const FString& OutputPath,
		const FBuildSettings& Settings,
		FBuildStats& OutStats,
		FString& OutError);
}
