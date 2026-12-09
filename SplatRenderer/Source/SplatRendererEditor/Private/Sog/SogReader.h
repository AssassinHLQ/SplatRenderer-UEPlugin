// Copyright (c) 2026 Splat Renderer contributors.
// SPDX-License-Identifier: MIT

#pragma once

#include "CoreMinimal.h"

#if WITH_EDITOR

/**
 * Reader for SOG (Spatially Ordered Gaussians) bundles.
 *
 * A SOG dataset is a set of lossless WebP property images plus a meta.json
 * manifest, either as a directory or as a single .sog zip (stored entries).
 * Positions, scales, rotations and colours are quantised into those images; see
 * https://developer.playcanvas.com/user-manual/gaussian-splatting/formats/sog/
 *
 * Both version 2 (26 bit "smallest three" quaternions, opacity = a / 255) and
 * version 3 (24 bit exponential map quaternions, opacity = (a / 204)^2) are
 * supported. Higher order SH and blind data are parsed but not imported, since
 * the renderer only consumes the DC term.
 */
struct FSogMeta
{
	int32 Version = 0;
	int64 Count = 0;

	/** Number of higher order SH bands present in the file (0 when absent). */
	int32 SHBands = 0;
	FString Generator;

	FVector3f MeansMin = FVector3f::ZeroVector;
	FVector3f MeansMax = FVector3f::ZeroVector;

	/** 256 log-domain scale values. */
	TArray<float> ScaleCodebook;
	/** 256 gamma-space DC colour values. */
	TArray<float> Sh0Codebook;

	bool IsValid() const { return Version >= 2 && Count > 0; }
};

/** Decoded splat arrays, in SOG space (identical to the source PLY frame). */
struct FSogSplatArrays
{
	int64 Count = 0;
	TArray<FVector3f> Positions;
	/** Linear (post exp) per-axis sizes. */
	TArray<FVector3f> Scales;
	/** Normalised, (x, y, z, w) ordering. */
	TArray<FQuat4f> Orientations;
	/** XYZ = gamma space base colour, W = linear opacity (may exceed 1 for v3). */
	TArray<FVector4f> ColorsAndOpacities;

	void Reset()
	{
		Count = 0;
		Positions.Reset();
		Scales.Reset();
		Orientations.Reset();
		ColorsAndOpacities.Reset();
	}
};

namespace SplatRendererSog
{
	/** Reads and validates meta.json without decoding any image. */
	bool ReadMeta(const FString& InPath, FSogMeta& OutMeta, FString& OutError);

	/**
	 * Decodes every property image and fills OutSplats.
	 * @param InPath	.sog file or a directory containing meta.json.
	 * @param InMeta	Metadata previously returned by ReadMeta.
	 */
	bool ReadSplats(const FString& InPath, const FSogMeta& InMeta, FSogSplatArrays& OutSplats, FString& OutError);

	/** True when InPath is a .sog bundle or a directory holding a meta.json. */
	bool IsSogPath(const FString& InPath);
}

#endif // WITH_EDITOR
