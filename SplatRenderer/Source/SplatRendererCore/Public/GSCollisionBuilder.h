// Copyright (c) 2026 Splat Renderer contributors.
// SPDX-License-Identifier: MIT
//
// Turns a splat scene into a collision mesh, following the same voxel pipeline
// that splat-transform exposes on the command line:
//
//   occupancy  ->  external fill (seal the outside)  ->  floor fill (ground)
//              ->  capsule carve (navigable space)   ->  surface mesh
//
// Everything is in Unreal units (centimetres) and in the same space as the
// imported splats, so the result lines up with the rendered scene.

#pragma once

#include "CoreMinimal.h"
#include "GaussianData.h"

namespace SplatCollision
{
	enum class EFillMode : uint8
	{
		/** No sealing. Good for objects that are already closed. */
		None,
		/** Flood fill the outside and seal everything unreachable (interior scans). */
		External,
		/** Fill every column up to its lowest solid voxel (exterior / terrain scans). */
		Floor,
	};

	struct FSettings
	{
		/** Voxel edge in centimetres. 5 cm matches splat-transform's 0.05 m default. */
		float VoxelSize = 5.0f;

		/** Splats below this opacity do not contribute occupancy. */
		float OpacityThreshold = 0.1f;

		EFillMode FillMode = EFillMode::None;

		/** Dilation used to bridge small gaps before filling, in centimetres. */
		float FillSize = 160.0f;

		bool bCarve = false;
		float CarveHeight = 160.0f;
		float CarveRadius = 20.0f;

		/** Where the carve flood fill starts. */
		FVector3f Seed = FVector3f::ZeroVector;

		/** Laplacian smoothing passes applied to the extracted surface. */
		int32 SmoothIterations = 0;
	};

	struct FMeshData
	{
		TArray<FVector3f> Vertices;
		TArray<int32> Triangles;
	};

	struct FBuildResult
	{
		FIntVector GridSize = FIntVector::ZeroValue;
		int32 SolidVoxels = 0;
		int32 Vertices = 0;
		int32 Triangles = 0;
		FBox3f Bounds = FBox3f(ForceInit);
		double Seconds = 0.0;
	};

	/**
	 * Voxelises Splats and extracts a closed surface. Returns false with an
	 * actionable message when the requested voxel size would need an unreasonable
	 * grid (raise VoxelSize or split the scene).
	 */
	SPLATRENDERERCORE_API bool BuildCollisionMesh(
		const FGaussianSplatData& Splats,
		const FSettings& Settings,
		FMeshData& OutMesh,
		FBuildResult& OutResult,
		FString& OutError);
}
