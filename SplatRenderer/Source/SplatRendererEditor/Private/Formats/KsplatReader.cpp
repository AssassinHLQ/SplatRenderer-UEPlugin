// Copyright (c) 2026 Splat Renderer contributors.
// SPDX-License-Identifier: MIT

#include "Formats/SplatReaders.h"

#if WITH_EDITOR

#include "Formats/FormatUtils.h"
#include "GaussianData.h"

DEFINE_LOG_CATEGORY_STATIC(LogSplatKsplat, Log, All);

namespace SplatFormats
{
	namespace
	{
		constexpr int32 MainHeaderSize = 4096;
		constexpr int32 SectionHeaderSize = 1024;
		constexpr int32 MaxSupportedCompressionMode = 2;

		struct FCompressionConfig
		{
			int32 CenterBytes;
			int32 ScaleBytes;
			int32 RotationBytes;
			int32 ColorBytes;
			int32 HarmonicsBytes;
			int32 ScaleStartByte;
			int32 RotationStartByte;
			int32 ColorStartByte;
			int32 HarmonicsStartByte;
		};

		const FCompressionConfig CompressionModes[3] =
		{
			{ 12, 12, 16, 4, 4, 12, 24, 40, 44 },
			{ 6, 6, 8, 4, 2, 6, 12, 20, 24 },
			{ 6, 6, 8, 4, 1, 6, 12, 20, 24 },
		};

		constexpr int32 HarmonicsComponentCounts[] = { 0, 9, 24, 45 };
	}

	bool ReadKsplat(const FString& Path, FGaussianSplatData& Out, FString& OutError)
	{
		TArray<uint8> Bytes;
		if (!LoadFileBytes(Path, Bytes, OutError))
		{
			return false;
		}

		const FByteReader Reader(Bytes.GetData(), Bytes.Num());
		if (Reader.GetSize() < MainHeaderSize)
		{
			OutError = TEXT("File is too small to be a .ksplat container.");
			return false;
		}

		const int32 MajorVersion = Reader.ReadU8(0);
		const int32 MinorVersion = Reader.ReadU8(1);
		if (MajorVersion != 0 || MinorVersion < 1)
		{
			OutError = FString::Printf(TEXT("Unsupported .ksplat version %d.%d."), MajorVersion, MinorVersion);
			return false;
		}

		const int32 MaxSections = static_cast<int32>(Reader.ReadU32(4));
		const int64 NumSplats = static_cast<int64>(Reader.ReadU32(16));
		const int32 CompressionMode = Reader.ReadU16(20);

		if (CompressionMode < 0 || CompressionMode > MaxSupportedCompressionMode)
		{
			OutError = FString::Printf(TEXT("Invalid .ksplat compression mode %d."), CompressionMode);
			return false;
		}

		if (NumSplats <= 0 || NumSplats > MAX_int32)
		{
			OutError = TEXT(".ksplat file contains no splats.");
			return false;
		}

		if (MaxSections <= 0 || !Reader.IsInRange(MainHeaderSize, static_cast<int64>(MaxSections) * SectionHeaderSize))
		{
			OutError = TEXT(".ksplat section table is truncated.");
			return false;
		}

		const FCompressionConfig& Config = CompressionModes[CompressionMode];
		const bool bCompressed = CompressionMode != 0;

		Out.Empty();
		Out.bHasNormals = false;
		Out.bHasHighOrderSH = false;
		Out.bHasMetallicRoughness = false;
		Out.Resize(static_cast<uint32>(NumSplats));

		int64 SplatIndex = 0;
		int64 SectionDataOffset = MainHeaderSize + static_cast<int64>(MaxSections) * SectionHeaderSize;

		for (int32 SectionIndex = 0; SectionIndex < MaxSections; ++SectionIndex)
		{
			const int64 SectionHeaderOffset = MainHeaderSize + static_cast<int64>(SectionIndex) * SectionHeaderSize;
			const int32 SectionSplats = static_cast<int32>(Reader.ReadU32(SectionHeaderOffset + 0));
			const int32 BucketCapacity = static_cast<int32>(Reader.ReadU32(SectionHeaderOffset + 8));
			const int32 BucketCount = static_cast<int32>(Reader.ReadU32(SectionHeaderOffset + 12));
			const float SpatialBlockSize = Reader.ReadF32(SectionHeaderOffset + 16);
			const int32 BucketStorageSize = Reader.ReadU16(SectionHeaderOffset + 20);
			const int32 QuantizationRange = static_cast<int32>(Reader.ReadU32(SectionHeaderOffset + 24));
			const int32 FullBuckets = static_cast<int32>(Reader.ReadU32(SectionHeaderOffset + 32));
			const int32 PartialBuckets = static_cast<int32>(Reader.ReadU32(SectionHeaderOffset + 36));
			const int32 HarmonicsDegree = Reader.ReadU16(SectionHeaderOffset + 40);

			if (SectionSplats == 0)
			{
				continue;
			}

			// Mode 0 stores raw floats, so buckets and the quantisation range are
			// unused and zips with zeros in those fields.
			if (HarmonicsDegree < 0 || HarmonicsDegree > 3
				|| (bCompressed && (BucketCapacity <= 0 || BucketCount <= 0)))
			{
				OutError = FString::Printf(TEXT(".ksplat section %d has invalid bucket metadata."), SectionIndex);
				return false;
			}

			const int32 EffectiveRange = QuantizationRange > 0 ? QuantizationRange : 1;
			const int32 SafeBucketCount = FMath::Max(BucketCount, 1);

			const int32 PartialMetaSize = PartialBuckets * 4;
			const int64 BucketStorageBytes = static_cast<int64>(BucketStorageSize) * BucketCount + PartialMetaSize;
			const int64 HarmonicsComponentCount = HarmonicsComponentCounts[HarmonicsDegree];
			const int32 BytesPerSplat = Config.CenterBytes + Config.ScaleBytes + Config.RotationBytes
				+ Config.ColorBytes + static_cast<int32>(HarmonicsComponentCount) * Config.HarmonicsBytes;
			const int64 SectionDataSize = static_cast<int64>(BytesPerSplat) * SectionSplats;

			const int64 BucketCenterOffset = SectionDataOffset + PartialMetaSize;
			const int64 SplatDataOffset = SectionDataOffset + BucketStorageBytes;

			if (!Reader.IsInRange(BucketCenterOffset, static_cast<int64>(SafeBucketCount) * 12)
				|| !Reader.IsInRange(SplatDataOffset, SectionDataSize))
			{
				OutError = FString::Printf(TEXT(".ksplat section %d payload is truncated."), SectionIndex);
				return false;
			}

			const float PositionScale = SpatialBlockSize * 0.5f / static_cast<float>(EffectiveRange);
			const int32 FullBucketSplats = FullBuckets * BucketCapacity;

			int32 PartialBucket = FullBuckets;
			int64 PartialBase = FullBucketSplats;

			for (int32 Local = 0; Local < SectionSplats; ++Local)
			{
				int32 Bucket = 0;
				if (!bCompressed)
				{
					// Mode 0 stores absolute floats: buckets are unused and both
					// bucket counts are typically zero.
					Bucket = 0;
				}
				else if (Local < FullBucketSplats)
				{
					Bucket = Local / BucketCapacity;
				}
				else
				{
					const int32 PartialIndex = PartialBucket - FullBuckets;
					if (PartialIndex < 0 || PartialIndex >= PartialBuckets)
					{
						OutError = TEXT(".ksplat partial bucket table is inconsistent.");
						return false;
					}

					const int32 CurrentSize = static_cast<int32>(Reader.ReadU32(SectionDataOffset + PartialIndex * 4));
					if (Local >= PartialBase + CurrentSize)
					{
						++PartialBucket;
						PartialBase += CurrentSize;
					}
					Bucket = PartialBucket;
				}

				Bucket = FMath::Clamp(Bucket, 0, SafeBucketCount - 1);

				if (SplatIndex >= NumSplats)
				{
					OutError = TEXT(".ksplat contains more splats than its header declares.");
					return false;
				}

				const int32 Target = static_cast<int32>(SplatIndex);
				const int64 Record = SplatDataOffset + static_cast<int64>(Local) * BytesPerSplat;

				float X = 0.0f;
				float Y = 0.0f;
				float Z = 0.0f;

				if (CompressionMode == 0)
				{
					X = Reader.ReadF32(Record + 0);
					Y = Reader.ReadF32(Record + 4);
					Z = Reader.ReadF32(Record + 8);
				}
				else
				{
					const float CenterX = Reader.ReadF32(BucketCenterOffset + Bucket * 12 + 0);
					const float CenterY = Reader.ReadF32(BucketCenterOffset + Bucket * 12 + 4);
					const float CenterZ = Reader.ReadF32(BucketCenterOffset + Bucket * 12 + 8);

					X = (static_cast<float>(Reader.ReadU16(Record + 0)) - EffectiveRange) * PositionScale + CenterX;
					Y = (static_cast<float>(Reader.ReadU16(Record + 2)) - EffectiveRange) * PositionScale + CenterY;
					Z = (static_cast<float>(Reader.ReadU16(Record + 4)) - EffectiveRange) * PositionScale + CenterZ;
				}

				Out.Positions[Target] = FVector3f(X, Y, Z);

				FVector3f Scale;
				if (bCompressed)
				{
					Scale = FVector3f(
						HalfToFloat(Reader.ReadU16(Record + Config.ScaleStartByte + 0)),
						HalfToFloat(Reader.ReadU16(Record + Config.ScaleStartByte + 2)),
						HalfToFloat(Reader.ReadU16(Record + Config.ScaleStartByte + 4)));
				}
				else
				{
					Scale = FVector3f(
						Reader.ReadF32(Record + Config.ScaleStartByte + 0),
						Reader.ReadF32(Record + Config.ScaleStartByte + 4),
						Reader.ReadF32(Record + Config.ScaleStartByte + 8));
				}
				Out.Scales[Target] = Scale;

				float R0 = 0.0f;
				float R1 = 0.0f;
				float R2 = 0.0f;
				float R3 = 0.0f;
				if (bCompressed)
				{
					R0 = HalfToFloat(Reader.ReadU16(Record + Config.RotationStartByte + 0));
					R1 = HalfToFloat(Reader.ReadU16(Record + Config.RotationStartByte + 2));
					R2 = HalfToFloat(Reader.ReadU16(Record + Config.RotationStartByte + 4));
					R3 = HalfToFloat(Reader.ReadU16(Record + Config.RotationStartByte + 6));
				}
				else
				{
					R0 = Reader.ReadF32(Record + Config.RotationStartByte + 0);
					R1 = Reader.ReadF32(Record + Config.RotationStartByte + 4);
					R2 = Reader.ReadF32(Record + Config.RotationStartByte + 8);
					R3 = Reader.ReadF32(Record + Config.RotationStartByte + 12);
				}

				// .ksplat stores rotations in PLY order: (w, x, y, z).
				FQuat4f Rotation(R1, R2, R3, R0);
				Rotation.Normalize();
				Out.Orientations[Target] = Rotation;

				// Colours are quantised with the DC harmonic scale, so the stored
				// byte is already the linear colour.
				Out.ZeroOrderHarmonicsCoefficientsAndOpacities[Target] = FVector4f(
					static_cast<float>(Reader.ReadU8(Record + Config.ColorStartByte + 0)) / 255.0f,
					static_cast<float>(Reader.ReadU8(Record + Config.ColorStartByte + 1)) / 255.0f,
					static_cast<float>(Reader.ReadU8(Record + Config.ColorStartByte + 2)) / 255.0f,
					static_cast<float>(Reader.ReadU8(Record + Config.ColorStartByte + 3)) / 255.0f);

				++SplatIndex;
			}

			SectionDataOffset += SectionDataSize + BucketStorageBytes;
		}

		if (SplatIndex != NumSplats)
		{
			OutError = FString::Printf(
				TEXT(".ksplat decoded %lld splats but the header declares %lld."), SplatIndex, NumSplats);
			return false;
		}

		Out.SplatCount = static_cast<uint32>(NumSplats);
		Out.RecalculateBounds();

		UE_LOG(LogSplatKsplat, Log, TEXT(".ksplat: %lld splats, compression mode %d, %d sections"),
			NumSplats, CompressionMode, MaxSections);

		return true;
	}
}

#endif // WITH_EDITOR
