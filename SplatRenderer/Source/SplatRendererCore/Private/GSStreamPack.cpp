// Copyright (c) 2026 Splat Renderer contributors.
// SPDX-License-Identifier: MIT

#include "GSStreamPack.h"

#include "HAL/FileManager.h"
#include "HAL/PlatformFileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

DEFINE_LOG_CATEGORY_STATIC(LogGSStreamPack, Log, All);

namespace SplatStream
{
	namespace
	{
		constexpr int32 HeaderSize = 128;
		constexpr int32 NodeEntrySize = 192;
		constexpr int32 MaxRecordStride = RecordLayout::BaseStride + RecordLayout::NormalStride + RecordLayout::MetallicRoughnessStride;

		/** Mirrors the on-disk node entry. Fixed size so the table can be written
		 *  before the payload offsets are known (patched in place afterwards). */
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

		static_assert(sizeof(FNodeEntryDisk) == NodeEntrySize, "Unexpected GSP node entry size");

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

		static_assert(sizeof(FHeaderDisk) == HeaderSize, "Unexpected GSP header size");
	}

	FPackReader::~FPackReader()
	{
		Close();
	}

	void FPackReader::Close()
	{
		Nodes.Reset();
		TotalSplats = 0;
		RecordFlags = 0;
		RecordStride = RecordLayout::BaseStride;
		MaxLevel = 0;
		bIsOpen = false;
		Path.Reset();
	}

	bool FPackReader::Open(const FString& InPath, FString& OutError)
	{
		Close();

		TUniquePtr<IFileHandle> Handle(FPlatformFileManager::Get().GetPlatformFile().OpenRead(*InPath));
		if (!Handle)
		{
			OutError = FString::Printf(TEXT("Unable to open '%s'"), *InPath);
			return false;
		}

		const int64 FileSize = Handle->Size();

		FHeaderDisk Header;
		if (FileSize < HeaderSize || !Handle->Read(reinterpret_cast<uint8*>(&Header), sizeof(Header)))
		{
			OutError = FString::Printf(TEXT("'%s' is too small to be a stream pack"), *InPath);
			return false;
		}

		if (Header.Magic != PackMagic)
		{
			OutError = FString::Printf(TEXT("'%s' is not a stream pack (bad magic)"), *InPath);
			return false;
		}

		if (Header.Version != PackVersion)
		{
			OutError = FString::Printf(TEXT("Stream pack version %u is not supported (expected %u)"), Header.Version, PackVersion);
			return false;
		}

		if (Header.NumNodes == 0 || Header.NodeTableOffset < HeaderSize)
		{
			OutError = FString::Printf(TEXT("'%s' has an empty or corrupt node table"), *InPath);
			return false;
		}

		const int64 NodeTableBytes = static_cast<int64>(Header.NumNodes) * NodeEntrySize;
		if (static_cast<int64>(Header.NodeTableOffset) + NodeTableBytes > FileSize)
		{
			OutError = FString::Printf(TEXT("'%s' node table runs past the end of the file"), *InPath);
			return false;
		}

		const int32 RequiredStride = SplatStream::GetRecordStride(Header.Flags);
		if (Header.Stride != static_cast<uint32>(RequiredStride) || RequiredStride > MaxRecordStride)
		{
			OutError = FString::Printf(TEXT("'%s' declares an inconsistent record stride (%u)"), *InPath, Header.Stride);
			return false;
		}

		TArray<uint8> TableBytes;
		TableBytes.SetNumUninitialized(static_cast<int32>(NodeTableBytes));
		if (!Handle->Seek(Header.NodeTableOffset) || !Handle->Read(TableBytes.GetData(), NodeTableBytes))
		{
			OutError = FString::Printf(TEXT("Failed to read the node table of '%s'"), *InPath);
			return false;
		}

		Nodes.SetNumUninitialized(static_cast<int32>(Header.NumNodes));
		for (int32 Index = 0; Index < Nodes.Num(); ++Index)
		{
			FNodeEntryDisk Disk;
			FMemory::Memcpy(&Disk, TableBytes.GetData() + static_cast<int64>(Index) * NodeEntrySize, sizeof(Disk));

			FNode& Node = Nodes[Index];
			Node.Center = FVector3f(Disk.Center[0], Disk.Center[1], Disk.Center[2]);
			Node.Radius = Disk.Radius;
			Node.BoundsMin = FVector3f(Disk.BoundsMin[0], Disk.BoundsMin[1], Disk.BoundsMin[2]);
			Node.BoundsMax = FVector3f(Disk.BoundsMax[0], Disk.BoundsMax[1], Disk.BoundsMax[2]);
			Node.Parent = Disk.Parent;
			Node.FirstChild = Disk.FirstChild;
			Node.NumChildren = Disk.NumChildren;
			Node.Level = Disk.Level;
			Node.LodCount = FMath::Clamp(Disk.LodCount, 0, MaxLods);

			for (int32 Lod = 0; Lod < MaxLods; ++Lod)
			{
				Node.Lods[Lod].Offset = Disk.Lods[Lod].Offset;
				Node.Lods[Lod].Count = Lod < Node.LodCount ? Disk.Lods[Lod].Count : 0;

				if (Node.Lods[Lod].Count > 0
					&& Node.Lods[Lod].Offset + static_cast<uint64>(Node.Lods[Lod].Count) * Header.Stride > static_cast<uint64>(FileSize))
				{
					OutError = FString::Printf(TEXT("'%s' node %d LOD %d points outside the file"), *InPath, Index, Lod);
					return false;
				}
			}
		}

		Path = InPath;
		Bounds = FBox3f(
			FVector3f(Header.BoundsMin[0], Header.BoundsMin[1], Header.BoundsMin[2]),
			FVector3f(Header.BoundsMax[0], Header.BoundsMax[1], Header.BoundsMax[2]));
		TotalSplats = static_cast<int64>(Header.TotalSplats);
		RecordFlags = Header.Flags;
		RecordStride = static_cast<int32>(Header.Stride);
		MaxLevel = static_cast<int32>(Header.MaxLevel);
		bIsOpen = true;

		return true;
	}

	bool FPackReader::ReadAt(int64 Offset, void* Dst, int64 Size) const
	{
		TUniquePtr<IFileHandle> Handle(FPlatformFileManager::Get().GetPlatformFile().OpenRead(*Path));
		if (!Handle)
		{
			return false;
		}

		return Handle->Seek(Offset) && Handle->Read(static_cast<uint8*>(Dst), Size);
	}

	int32 FPackReader::SelectLod(int32 NodeIndex, float ScreenRadiusPx, float FullDetailRadiusPx) const
	{
		if (!Nodes.IsValidIndex(NodeIndex))
		{
			return 0;
		}

		const FNode& Node = Nodes[NodeIndex];
		if (Node.LodCount <= 1)
		{
			return 0;
		}

		// Every extra LOD halves the splat count, so halving the on-screen size
		// costs one LOD step. That keeps a roughly constant splat density.
		const float SafeFullDetail = FMath::Max(FullDetailRadiusPx, 1.0f);
		float Step = 0.0f;
		if (ScreenRadiusPx < SafeFullDetail)
		{
			Step = FMath::Log2(SafeFullDetail / FMath::Max(ScreenRadiusPx, 0.01f));
		}

		return FMath::Clamp(FMath::FloorToInt(Step), 0, Node.LodCount - 1);
	}

	bool FPackReader::ReadNode(int32 NodeIndex, int32 Lod, FGaussianSplatData& Out, FString& OutError) const
	{
		if (!bIsOpen || !Nodes.IsValidIndex(NodeIndex))
		{
			OutError = TEXT("Stream pack is not open");
			return false;
		}

		const FNode& Node = Nodes[NodeIndex];
		Lod = FMath::Clamp(Lod, 0, FMath::Max(Node.LodCount - 1, 0));
		const FNodeLod& LodInfo = Node.Lods[Lod];

		Out.Empty();
		if (LodInfo.Count == 0)
		{
			return true;
		}

		const int64 ByteCount = static_cast<int64>(LodInfo.Count) * RecordStride;
		TArray<uint8> Bytes;
		Bytes.SetNumUninitialized(static_cast<int32>(ByteCount));

		if (!ReadAt(static_cast<int64>(LodInfo.Offset), Bytes.GetData(), ByteCount))
		{
			OutError = FString::Printf(TEXT("Failed to read %lld bytes at offset %llu"), ByteCount, LodInfo.Offset);
			return false;
		}

		const bool bNormals = HasNormals();
		const bool bMetallicRoughness = (RecordFlags & static_cast<uint32>(ERecordFlags::MetallicRoughness)) != 0;

		Out.bHasNormals = bNormals;
		Out.bHasHighOrderSH = false;
		Out.bHasMetallicRoughness = bMetallicRoughness;
		Out.Resize(LodInfo.Count);

		for (uint32 Index = 0; Index < LodInfo.Count; ++Index)
		{
			const uint8* Record = Bytes.GetData() + static_cast<int64>(Index) * RecordStride;

			float Values[4];
			auto ReadFloats = [Record](int32 Offset, float* Dst, int32 Num)
			{
				FMemory::Memcpy(Dst, Record + Offset, sizeof(float) * Num);
			};

			ReadFloats(RecordLayout::Position, Values, 3);
			Out.Positions[Index] = FVector3f(Values[0], Values[1], Values[2]);

			ReadFloats(RecordLayout::Scale, Values, 3);
			Out.Scales[Index] = FVector3f(Values[0], Values[1], Values[2]);

			ReadFloats(RecordLayout::Rotation, Values, 4);
			FQuat4f Rotation(Values[0], Values[1], Values[2], Values[3]);
			Rotation.Normalize();
			Out.Orientations[Index] = Rotation;

			ReadFloats(RecordLayout::Color, Values, 4);
			Out.ZeroOrderHarmonicsCoefficientsAndOpacities[Index] = FVector4f(Values[0], Values[1], Values[2], Values[3]);

			if (bNormals)
			{
				ReadFloats(RecordLayout::Normal, Values, 3);
				Out.Normals[Index] = FVector3f(Values[0], Values[1], Values[2]);
			}

			if (bMetallicRoughness)
			{
				ReadFloats(RecordLayout::MetallicRoughness, Values, 2);
				Out.MetallicRoughness[Index] = FVector2f(Values[0], Values[1]);
			}
		}

		Out.RecalculateBounds();
		return true;
	}

	void SelectNodes(const FPackReader& Pack, const FSelectionParams& Params, TArray<FSelectedNode>& OutNodes)
	{
		OutNodes.Reset();

		if (!Pack.IsOpen() || Pack.GetNodeCount() == 0)
		{
			return;
		}

		const float HalfFovRadians = FMath::DegreesToRadians(FMath::Clamp(Params.VerticalFovDegrees, 1.0f, 179.0f)) * 0.5f;
		const float PixelsPerRadian = Params.ViewportHeight * 0.5f / FMath::Tan(HalfFovRadians);
		const FVector3f ViewLocation = Params.ViewLocation;

		const TArray<FNode>& Nodes = Pack.GetNodes();
		for (int32 NodeIndex = 0; NodeIndex < Nodes.Num(); ++NodeIndex)
		{
			const FNode& Node = Nodes[NodeIndex];
			if (Node.LodCount <= 0 || Node.Radius <= 0.0f)
			{
				continue;
			}

			const float CenterDistance = FVector3f::Dist(ViewLocation, Node.Center);

			if (Params.MaxDrawDistance > 0.0f && CenterDistance - Node.Radius > Params.MaxDrawDistance)
			{
				continue;
			}

			const float ProjectionDistance = FMath::Max(CenterDistance, Node.Radius * 0.5f);
			const float ScreenRadius = Node.Radius * PixelsPerRadian / FMath::Max(ProjectionDistance, 1.0f);

			if (ScreenRadius < Params.MinRadiusPx)
			{
				continue;
			}

			const int32 Lod = Pack.SelectLod(NodeIndex, ScreenRadius, Params.FullDetailRadiusPx);

			FSelectedNode Selected;
			Selected.NodeIndex = NodeIndex;
			Selected.Lod = Lod;
			Selected.SplatCount = static_cast<int32>(Node.Lods[Lod].Count);
			Selected.Priority = ScreenRadius;
			Selected.Distance = CenterDistance;
			OutNodes.Add(Selected);
		}

		OutNodes.Sort([](const FSelectedNode& A, const FSelectedNode& B)
		{
			return A.Priority > B.Priority;
		});

		// Spend the budget on the most visible nodes first. A node that does not
		// fit is retried at a coarser LOD before being dropped, so a huge splat
		// right in front of the camera degrades instead of disappearing.
		int32 Remaining = FMath::Max(Params.SplatBudget, 0);
		int32 Write = 0;
		for (int32 Index = 0; Index < OutNodes.Num(); ++Index)
		{
			FSelectedNode Candidate = OutNodes[Index];

			if (Candidate.SplatCount <= 0)
			{
				continue;
			}

			if (Candidate.SplatCount > Remaining)
			{
				const int32 NodeLodCount = Nodes[Candidate.NodeIndex].LodCount;
				bool bFound = false;
				for (int32 Lod = Candidate.Lod + 1; Lod < NodeLodCount; ++Lod)
				{
					const int32 Count = static_cast<int32>(Nodes[Candidate.NodeIndex].Lods[Lod].Count);
					if (Count > 0 && Count <= Remaining)
					{
						Candidate.Lod = Lod;
						Candidate.SplatCount = Count;
						bFound = true;
						break;
					}
				}

				if (!bFound)
				{
					continue;
				}
			}

			Remaining -= Candidate.SplatCount;
			OutNodes[Write++] = Candidate;

			if (Remaining <= 0)
			{
				break;
			}
		}

		OutNodes.SetNum(Write);
	}
}
