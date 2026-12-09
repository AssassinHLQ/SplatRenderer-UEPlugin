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
	/**
	 * Import transform applied while streaming. Kept as plain integers so the
	 * packer does not depend on the editor's swizzle enum.
	 * Axis codes: 0 = X, 1 = Y, 2 = Z, 3 = -X, 4 = -Y, 5 = -Z.
	 */
	struct FStreamTransform
	{
		float ScaleFactor = 100.0f;
		int32 Swizzle[3] = { 2, 0, 4 };
		bool bGammaCorrection = false;
		bool bOpacityAsAlpha = false;
	};

	/**
	 * Builds a pack straight from a binary little endian PLY without ever holding
	 * the whole scene in memory: one pass for bounds, one pass that spills records
	 * into per-cell files, then one pass per cell. Peak memory is bounded by the
	 * cell size, so a billion splats can be packed on a normal workstation.
	 *
	 * Only the standard 3DGS attribute set is read (positions, DC colour or rgb,
	 * opacity, scale, rotation); higher order SH and normals are ignored, which
	 * matches what a stream pack stores.
	 */
	SPLATRENDERERCORE_API bool BuildPackFromPly(
		const FString& PlyPath,
		const FString& OutputPath,
		const FBuildSettings& Settings,
		const FStreamTransform& Transform,
		FBuildStats& OutStats,
		FString& OutError);

	SPLATRENDERERCORE_API bool BuildPack(
		const FGaussianSplatData& Source,
		const FString& OutputPath,
		const FBuildSettings& Settings,
		FBuildStats& OutStats,
		FString& OutError);
}
