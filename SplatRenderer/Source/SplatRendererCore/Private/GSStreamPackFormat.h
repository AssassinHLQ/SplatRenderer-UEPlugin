// Copyright (c) 2026 Splat Renderer contributors.
// SPDX-License-Identifier: MIT
//
// On-disk layout shared by the pack writer paths. Kept in one place so the
// in-memory builder, the streaming builder and the reader cannot drift apart.

#pragma once

#include "CoreMinimal.h"
#include "GSStreamPack.h"

namespace SplatStream
{
	namespace Detail
	{
		inline constexpr int32 HeaderSize = 128;
		inline constexpr int32 NodeEntrySize = 192;
		inline constexpr int32 MortonBits = 21;

		struct FHeaderDisk
		{
			uint32 Magic;
			uint32 Version;
			uint32 NumNodes;
			uint32 MaxLevel;
			uint64 NodeTableOffset;
			uint64 TotalSplats;
			uint32 Flags;
			uint32 Stride;
			float BoundsMin[3];
			float BoundsMax[3];
			uint8 Reserved[64];
		};

		struct FNodeEntryDisk
		{
			float Center[3];
			float Radius;
			float BoundsMin[3];
			float BoundsMax[3];
			int32 Parent;
			int32 FirstChild;
			int32 NumChildren;
			int32 Level;
			int32 LodCount;
			int32 Reserved;
			struct
			{
				uint64 Offset;
				uint32 Count;
				uint32 Reserved;
			} Lods[MaxLods];
		};

		static_assert(sizeof(FHeaderDisk) == HeaderSize, "Unexpected GSP header size");
		static_assert(sizeof(FNodeEntryDisk) == NodeEntrySize, "Unexpected GSP node entry size");

		/** Interleaves three 21 bit coordinates into 63 bits, x in bit 0. */
		inline uint64 Morton3D(uint32 X, uint32 Y, uint32 Z)
		{
			auto Split = [](uint64 Value)
			{
				Value &= 0x1fffff;
				Value = (Value | Value << 32) & 0x1f00000000ffffull;
				Value = (Value | Value << 16) & 0x1f0000ff0000ffull;
				Value = (Value | Value << 8) & 0x100f00f00f00f00full;
				Value = (Value | Value << 4) & 0x10c30c30c30c30c3ull;
				Value = (Value | Value << 2) & 0x1249249249249249ull;
				return Value;
			};

			return Split(X) | (Split(Y) << 1) | (Split(Z) << 2);
		}

		/** Writes one packed splat record (56 bytes, no optional channels). */
		inline void WriteRecord(uint8* Dst, const FVector3f& Position, const FVector3f& Scale, const FQuat4f& Rotation, const FVector4f& Color)
		{
			float* Floats = reinterpret_cast<float*>(Dst);
			Floats[0] = Position.X;
			Floats[1] = Position.Y;
			Floats[2] = Position.Z;
			Floats[3] = Scale.X;
			Floats[4] = Scale.Y;
			Floats[5] = Scale.Z;
			Floats[6] = Rotation.X;
			Floats[7] = Rotation.Y;
			Floats[8] = Rotation.Z;
			Floats[9] = Rotation.W;
			Floats[10] = Color.X;
			Floats[11] = Color.Y;
			Floats[12] = Color.Z;
			Floats[13] = Color.W;
		}

		inline FVector3f ReadRecordPosition(const uint8* Src)
		{
			const float* Floats = reinterpret_cast<const float*>(Src);
			return FVector3f(Floats[0], Floats[1], Floats[2]);
		}
	}
}
