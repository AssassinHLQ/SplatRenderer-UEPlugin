// Copyright (c) 2026 Splat Renderer contributors.
// SPDX-License-Identifier: MIT
//
// GSP - Gaussian Stream Pack.
//
// A single file holding an octree of splat chunks, where every chunk carries a
// chain of decimated versions. This is what makes scenes with hundreds of
// millions of splats usable: the renderer only ever holds the chunks the camera
// can see, at the density it can resolve.
//
// Layout
// ------
//   [header]        fixed 128 bytes
//   [node table]    NumNodes * 192 bytes
//   [node payloads] raw splat records, each LOD stored contiguously
//
// A splat record is 14 floats (position, scale, rotation, colour+opacity) plus
// optional normals and metallic/roughness, so a stride of 56, 68 or 76 bytes.
//
// All values are little endian, matching every platform Unreal ships on.

#pragma once

#include "CoreMinimal.h"
#include "GaussianData.h"

namespace SplatStream
{
	inline constexpr uint32 PackMagic = 0x4B505347; // 'GSPK'
	inline constexpr uint32 PackVersion = 1;
	inline constexpr int32 MaxLods = 8;

	enum class ERecordFlags : uint32
	{
		None = 0,
		Normals = 1u << 0,
		MetallicRoughness = 1u << 1,
	};

	inline uint32 operator|(ERecordFlags A, ERecordFlags B) { return static_cast<uint32>(A) | static_cast<uint32>(B); }

	namespace RecordLayout
	{
		// Byte offsets inside one splat record.
		inline constexpr int32 Position = 0;   // 3 x float
		inline constexpr int32 Scale = 12;     // 3 x float
		inline constexpr int32 Rotation = 24;  // 4 x float (x, y, z, w)
		inline constexpr int32 Color = 40;     // 4 x float (r, g, b, opacity)
		inline constexpr int32 Normal = 56;    // 3 x float, when ERecordFlags::Normals
		inline constexpr int32 MetallicRoughness = 68; // 2 x float, when ERecordFlags::MetallicRoughness

		inline constexpr int32 BaseStride = 56;
		inline constexpr int32 NormalStride = 12;
		inline constexpr int32 MetallicRoughnessStride = 8;
	}

	/** Size in bytes of one splat record for the given flag set. */
	inline int32 GetRecordStride(uint32 Flags)
	{
		int32 Stride = RecordLayout::BaseStride;
		if (Flags & static_cast<uint32>(ERecordFlags::Normals))
		{
			Stride += RecordLayout::NormalStride;
		}
		if (Flags & static_cast<uint32>(ERecordFlags::MetallicRoughness))
		{
			Stride += RecordLayout::MetallicRoughnessStride;
		}
		return Stride;
	}

	struct FNodeLod
	{
		uint64 Offset = 0;
		uint32 Count = 0;
	};

	struct FNode
	{
		FVector3f Center = FVector3f::ZeroVector;
		float Radius = 0.0f;
		FVector3f BoundsMin = FVector3f::ZeroVector;
		FVector3f BoundsMax = FVector3f::ZeroVector;

		int32 Parent = INDEX_NONE;
		int32 FirstChild = INDEX_NONE;
		int32 NumChildren = 0;
		int32 Level = 0;
		int32 LodCount = 0;

		FNodeLod Lods[MaxLods];

		const FNodeLod& GetLod(int32 Lod) const { return Lods[FMath::Clamp(Lod, 0, LodCount - 1)]; }
	};

	/**
	 * Read-only view over a GSP file. Header and node table are loaded up front
	 * (a few MB for a million node scene); splat payloads are read on demand, and
	 * ReadNode is safe to call from worker threads.
	 */
	class SPLATRENDERERCORE_API FPackReader
	{
	public:
		FPackReader() = default;
		~FPackReader();

		FPackReader(const FPackReader&) = delete;
		FPackReader& operator=(const FPackReader&) = delete;

		bool Open(const FString& InPath, FString& OutError);
		void Close();
		bool IsOpen() const { return bIsOpen; }

		const FString& GetPath() const { return Path; }
		int32 GetNodeCount() const { return Nodes.Num(); }
		const TArray<FNode>& GetNodes() const { return Nodes; }
		const FNode& GetNode(int32 Index) const { return Nodes[Index]; }

		int64 GetTotalSplats() const { return TotalSplats; }
		const FBox3f& GetBounds() const { return Bounds; }
		uint32 GetRecordFlags() const { return RecordFlags; }
		int32 GetRecordStride() const { return RecordStride; }
		int32 GetMaxLevel() const { return MaxLevel; }
		bool HasNormals() const { return (RecordFlags & static_cast<uint32>(ERecordFlags::Normals)) != 0; }

		/** Picks the LOD whose resolution suits a node that covers ScreenRadiusPx
		 *  pixels. FullDetailRadiusPx is the radius at which LOD 0 is used. */
		int32 SelectLod(int32 NodeIndex, float ScreenRadiusPx, float FullDetailRadiusPx) const;

		/** Reads one node at one LOD into Out. Safe to call from any thread. */
		bool ReadNode(int32 NodeIndex, int32 Lod, FGaussianSplatData& Out, FString& OutError) const;

	private:
		bool ReadAt(int64 Offset, void* Dst, int64 Size) const;

	private:
		FString Path;
		FBox3f Bounds = FBox3f(ForceInit);
		int64 TotalSplats = 0;
		uint32 RecordFlags = 0;
		int32 RecordStride = RecordLayout::BaseStride;
		int32 MaxLevel = 0;
		bool bIsOpen = false;
		TArray<FNode> Nodes;
	};

	/** One node chosen by the streaming policy. */
	struct FSelectedNode
	{
		int32 NodeIndex = INDEX_NONE;
		int32 Lod = 0;
		int32 SplatCount = 0;
		/** Larger is more important; used to spend a splat budget. */
		float Priority = 0.0f;
		/** Distance from the view position to the node centre, in cm. */
		float Distance = 0.0f;
	};

	struct FSelectionParams
	{
		FVector3f ViewLocation = FVector3f::ZeroVector;
		float VerticalFovDegrees = 60.0f;
		float ViewportHeight = 1080.0f;
		/** Maximum resident splats. Nodes are taken in priority order. */
		int32 SplatBudget = 3000000;
		/** 0 disables the distance cutoff. */
		float MaxDrawDistance = 0.0f;
		/** Screen radius (in pixels) at which a node is drawn at LOD 0. */
		float FullDetailRadiusPx = 192.0f;
		/** Nodes smaller than this many pixels are skipped entirely. */
		float MinRadiusPx = 1.0f;
	};

	/** Shared LOD selection policy, used by the runtime component and by tests. */
	SPLATRENDERERCORE_API void SelectNodes(const FPackReader& Pack, const FSelectionParams& Params, TArray<FSelectedNode>& OutNodes);
}
