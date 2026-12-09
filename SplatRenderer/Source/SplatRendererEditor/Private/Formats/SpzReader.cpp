// Copyright (c) 2026 Splat Renderer contributors.
// SPDX-License-Identifier: MIT

#include "Formats/SplatReaders.h"

#if WITH_EDITOR

#include "Formats/FormatUtils.h"
#include "GaussianData.h"

DEFINE_LOG_CATEGORY_STATIC(LogSplatSpz, Log, All);

namespace SplatFormats
{
	namespace
	{
		constexpr uint32 SpzMagic = 0x5053474E; // 'NGSP'
		constexpr int32 SpzMinimumVersion = 2;
		constexpr int32 SpzLatestGzipVersion = 3;
		constexpr int32 SpzZstdVersion = 4;
		constexpr int32 SpzHeaderSize = 16;
		constexpr float SpzColorScale = 0.15f;

		/** Number of higher order SH scalars per splat for degrees 0..4. */
		constexpr int32 ShComponentCounts[] = { 0, 9, 24, 45, 72 };
	}

	bool ReadSpz(const FString& Path, FGaussianSplatData& Out, FString& OutError)
	{
		TArray<uint8> FileBytes;
		if (!LoadFileBytes(Path, FileBytes, OutError))
		{
			return false;
		}

		// v2/v3 are a single gzip stream; the 16 byte header lives inside it.
		const bool bGzip = FileBytes.Num() > 2 && FileBytes[0] == 0x1F && FileBytes[1] == 0x8B;
		if (!bGzip)
		{
			const FByteReader Raw(FileBytes.GetData(), FileBytes.Num());
			const uint32 RawMagic = Raw.ReadU32(0);
			const uint32 RawVersion = Raw.ReadU32(4);
			if (RawMagic == SpzMagic && RawVersion >= SpzZstdVersion)
			{
				OutError = FString::Printf(
					TEXT("SPZ v%u uses ZSTD streams, which this importer does not decode yet. ")
					TEXT("Re-export as SPZ v3, PLY, SOG or KSPLAT."), RawVersion);
			}
			else
			{
				OutError = TEXT("Not a gzip compressed SPZ file.");
			}
			return false;
		}

		TArray<uint8> Plain;
		if (!GunzipBuffer(FileBytes.GetData(), FileBytes.Num(), Plain, OutError))
		{
			OutError = FString::Printf(TEXT("SPZ gzip stream is invalid: %s"), *OutError);
			return false;
		}

		const FByteReader Reader(Plain.GetData(), Plain.Num());
		if (!Reader.IsInRange(0, SpzHeaderSize))
		{
			OutError = TEXT("SPZ payload is shorter than its header.");
			return false;
		}

		const uint32 Magic = Reader.ReadU32(0);
		if (Magic != SpzMagic)
		{
			OutError = TEXT("SPZ magic is missing after decompression.");
			return false;
		}

		const int32 Version = static_cast<int32>(Reader.ReadU32(4));
		if (Version < SpzMinimumVersion || Version > SpzLatestGzipVersion)
		{
			OutError = FString::Printf(TEXT("Unsupported SPZ version %d (supported: 2, 3)."), Version);
			return false;
		}

		const int64 NumSplats = static_cast<int64>(Reader.ReadU32(8));
		const int32 ShDegree = Reader.ReadU8(12);
		const int32 FractionalBits = Reader.ReadU8(13);
		const bool bAntialiased = (Reader.ReadU8(14) & 0x1) != 0;

		if (NumSplats <= 0 || NumSplats > MAX_int32)
		{
			OutError = FString::Printf(TEXT("SPZ declares an invalid splat count (%lld)."), NumSplats);
			return false;
		}

		if (ShDegree < 0 || ShDegree > 4)
		{
			OutError = FString::Printf(TEXT("SPZ declares an unsupported SH degree (%d)."), ShDegree);
			return false;
		}

		const int64 PositionsOffset = SpzHeaderSize;
		const int64 AlphasOffset = PositionsOffset + NumSplats * 9;
		const int64 ColorsOffset = AlphasOffset + NumSplats;
		const int64 ScalesOffset = ColorsOffset + NumSplats * 3;
		const int64 RotationsOffset = ScalesOffset + NumSplats * 3;
		const int64 RotationStride = Version == 2 ? 3 : 4;
		const int64 ShOffset = RotationsOffset + NumSplats * RotationStride;
		const int64 Required = ShOffset + NumSplats * ShComponentCounts[ShDegree];

		if (Reader.GetSize() < Required)
		{
			OutError = FString::Printf(
				TEXT("SPZ payload is truncated: %lld bytes present, %lld required."), Reader.GetSize(), Required);
			return false;
		}

		Out.Empty();
		Out.bHasNormals = false;
		Out.bHasHighOrderSH = false; // the renderer only uses the DC term
		Out.bHasMetallicRoughness = false;
		Out.Resize(static_cast<uint32>(NumSplats));

		const float PositionScale = 1.0f / static_cast<float>(1 << FractionalBits);
		const float SqrtHalf = FMath::Sqrt(0.5f);
		const float ComponentScale = SqrtHalf / 511.0f;

		for (int64 Index = 0; Index < NumSplats; ++Index)
		{
			const int32 Target = static_cast<int32>(Index);

			const int64 PositionBase = PositionsOffset + Index * 9;
			Out.Positions[Target] = FVector3f(
				Reader.ReadI24(PositionBase) * PositionScale,
				Reader.ReadI24(PositionBase + 3) * PositionScale,
				Reader.ReadI24(PositionBase + 6) * PositionScale);

			// Colour: SPZ stores the DC harmonic with its own 0.15 scale.
			const int64 ColorBase = ColorsOffset + Index * 3;
			for (int32 Channel = 0; Channel < 3; ++Channel)
			{
				const float Dc = (static_cast<float>(Reader.ReadU8(ColorBase + Channel)) / 255.0f - 0.5f) / SpzColorScale;
				Out.ZeroOrderHarmonicsCoefficientsAndOpacities[Target][Channel] =
					FMath::Clamp(Dc * SH_C0 + 0.5f, 0.0f, 1.0f);
			}

			Out.ZeroOrderHarmonicsCoefficientsAndOpacities[Target].W =
				static_cast<float>(Reader.ReadU8(AlphasOffset + Index)) / 255.0f;

			const int64 ScaleBase = ScalesOffset + Index * 3;
			Out.Scales[Target] = FVector3f(
				FMath::Exp(static_cast<float>(Reader.ReadU8(ScaleBase + 0)) / 16.0f - 10.0f),
				FMath::Exp(static_cast<float>(Reader.ReadU8(ScaleBase + 1)) / 16.0f - 10.0f),
				FMath::Exp(static_cast<float>(Reader.ReadU8(ScaleBase + 2)) / 16.0f - 10.0f));

			float Qx = 0.0f;
			float Qy = 0.0f;
			float Qz = 0.0f;
			float Qw = 1.0f;

			if (Version == 2)
			{
				const int64 RotationBase = RotationsOffset + Index * 3;
				Qx = static_cast<float>(Reader.ReadU8(RotationBase + 0)) / 127.5f - 1.0f;
				Qy = static_cast<float>(Reader.ReadU8(RotationBase + 1)) / 127.5f - 1.0f;
				Qz = static_cast<float>(Reader.ReadU8(RotationBase + 2)) / 127.5f - 1.0f;
				Qw = FMath::Sqrt(FMath::Max(0.0f, 1.0f - (Qx * Qx + Qy * Qy + Qz * Qz)));
			}
			else
			{
				// Smallest three: 2 bit omitted index, then three 10 bit components
				// (9 bit magnitude + sign) packed from the low end.
				uint32 Packed = Reader.ReadU32(RotationsOffset + Index * 4);
				const uint32 Largest = Packed >> 30;
				float Components[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
				float SumSquares = 0.0f;

				for (int32 Component = 3; Component >= 0; --Component)
				{
					if (Component == static_cast<int32>(Largest))
					{
						continue;
					}

					const float Magnitude = static_cast<float>(Packed & 0x1FF) * ComponentScale;
					const bool bNegative = ((Packed >> 9) & 1) != 0;
					Packed >>= 10;

					const float Value = bNegative ? -Magnitude : Magnitude;
					Components[Component] = Value;
					SumSquares += Value * Value;
				}

				Components[Largest] = FMath::Sqrt(FMath::Max(0.0f, 1.0f - SumSquares));

				Qx = Components[0];
				Qy = Components[1];
				Qz = Components[2];
				Qw = Components[3];
			}

			FQuat4f Rotation(Qx, Qy, Qz, Qw);
			Rotation.Normalize();
			Out.Orientations[Target] = Rotation;
		}

		Out.SplatCount = static_cast<uint32>(NumSplats);
		Out.RecalculateBounds();

		UE_LOG(LogSplatSpz, Log, TEXT("SPZ v%d: %lld splats, SH degree %d, %d fractional bits%s"),
			Version, NumSplats, ShDegree, FractionalBits, bAntialiased ? TEXT(", antialiased") : TEXT(""));

		return true;
	}
}

#endif // WITH_EDITOR
