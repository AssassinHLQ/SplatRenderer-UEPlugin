// Copyright (c) 2026 Splat Renderer contributors.
// SPDX-License-Identifier: MIT

#include "GSStreamPackBuilder.h"

#include "GSStreamPack.h"
#include "GaussianData.h"

#include "HAL/PlatformFileManager.h"
#include "HAL/PlatformTime.h"
#include "Misc/ScopeLock.h"

DEFINE_LOG_CATEGORY_STATIC(LogGSStreamBuild, Log, All);

namespace SplatStream
{
	namespace
	{
		constexpr int32 HeaderSize = 128;
		constexpr int32 NodeEntrySize = 192;
		constexpr int32 MortonBits = 21;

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
		uint64 Morton3D(uint32 X, uint32 Y, uint32 Z)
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

		struct FBuildNode
		{
			int32 Start = 0;
			int32 Count = 0;
			int32 Depth = 0;
			FVector3f Min = FVector3f::ZeroVector;
			FVector3f Max = FVector3f::ZeroVector;
		};

		class FBuilder
		{
		public:
			FBuilder(const FGaussianSplatData& InSource, const FBuildSettings& InSettings)
				: Source(InSource)
				, Settings(InSettings)
			{
				Settings.TargetNodeSplats = FMath::Max(Settings.TargetNodeSplats, 1024);
				Settings.MaxLods = FMath::Clamp(Settings.MaxLods, 1, MaxLods);
				Settings.MaxDepth = FMath::Clamp(Settings.MaxDepth, 1, 12);
			}

			bool Run(const FString& OutputPath, FBuildStats& OutStats, FString& OutError);

		private:
			bool BuildOrder(FString& OutError);
			void CollectNodes();
			void SortRange(int32 Start, int32 Count);
			void Recurse(int32 Start, int32 Count, int32 Depth);
			void EmitNode(int32 Start, int32 Count, int32 Depth);
			void EncodeRecord(int32 SplatIndex, uint8* Dst) const;

		private:
			const FGaussianSplatData& Source;
			FBuildSettings Settings;

			TArray<int32> Order;   // source splat indices, spatially sorted
			TArray<uint64> Keys;   // morton code per source splat index
			TArray<int32> Scratch; // partition scratch

			TArray<FBuildNode> Nodes;

			FVector3f BoundsMin = FVector3f::ZeroVector;
			FVector3f BoundsMax = FVector3f::ZeroVector;

			int32 GridDepth = 0;
			int32 NumCells = 0;

			uint32 RecordFlags = 0;
			int32 RecordStride = RecordLayout::BaseStride;
		};

		bool FBuilder::BuildOrder(FString& OutError)
		{
			const int32 SourceCount = static_cast<int32>(Source.SplatCount);
			if (SourceCount <= 0)
			{
				OutError = TEXT("Source contains no splats");
				return false;
			}

			if (Source.Positions.Num() < SourceCount
				|| Source.Scales.Num() < SourceCount
				|| Source.Orientations.Num() < SourceCount
				|| Source.ZeroOrderHarmonicsCoefficientsAndOpacities.Num() < SourceCount)
			{
				OutError = TEXT("Source splat arrays are smaller than SplatCount");
				return false;
			}

			if (Source.bHasNormals && Source.Normals.Num() < SourceCount)
			{
				OutError = TEXT("Source declares normals but the array is short");
				return false;
			}

			if (Source.bHasMetallicRoughness && Source.MetallicRoughness.Num() < SourceCount)
			{
				OutError = TEXT("Source declares metallic/roughness but the array is short");
				return false;
			}

			RecordFlags = 0;
			if (Source.UseNormals())
			{
				RecordFlags |= static_cast<uint32>(ERecordFlags::Normals);
			}
			if (Source.bHasMetallicRoughness)
			{
				RecordFlags |= static_cast<uint32>(ERecordFlags::MetallicRoughness);
			}
			RecordStride = GetRecordStride(RecordFlags);

			// Transparent splats cost memory and sorting time but contribute
			// nothing, so drop them at build time.
			const float AlphaCutoff = Settings.bDropTransparent ? (1.0f / 255.0f) : 0.0f;

			Order.Reset(SourceCount);
			BoundsMin = FVector3f(TNumericLimits<float>::Max());
			BoundsMax = FVector3f(-TNumericLimits<float>::Max());

			for (int32 Index = 0; Index < SourceCount; ++Index)
			{
				const FVector3f& Position = Source.Positions[Index];
				if (!FMath::IsFinite(Position.X) || !FMath::IsFinite(Position.Y) || !FMath::IsFinite(Position.Z))
				{
					continue;
				}

				if (Source.ZeroOrderHarmonicsCoefficientsAndOpacities[Index].W < AlphaCutoff)
				{
					continue;
				}

				Order.Add(Index);
				BoundsMin = FVector3f(
					FMath::Min(BoundsMin.X, Position.X),
					FMath::Min(BoundsMin.Y, Position.Y),
					FMath::Min(BoundsMin.Z, Position.Z));
				BoundsMax = FVector3f(
					FMath::Max(BoundsMax.X, Position.X),
					FMath::Max(BoundsMax.Y, Position.Y),
					FMath::Max(BoundsMax.Z, Position.Z));
			}

			const int32 ActiveCount = Order.Num();
			if (ActiveCount == 0)
			{
				OutError = TEXT("All splats were filtered out (transparent or non finite)");
				return false;
			}

			// Guard against flat scenes: a zero extent would divide by zero.
			FVector3f Extent = BoundsMax - BoundsMin;
			for (int32 Axis = 0; Axis < 3; ++Axis)
			{
				if (Extent[Axis] <= KINDA_SMALL_NUMBER)
				{
					Extent[Axis] = 1.0f;
					BoundsMin[Axis] -= 0.5f;
					BoundsMax[Axis] += 0.5f;
				}
			}

			// Quantise positions once; the morton code doubles as the spatial
			// ordering and as the key for the node partition below.
			const float ScaleX = static_cast<float>((1 << MortonBits) - 1) / Extent.X;
			const float ScaleY = static_cast<float>((1 << MortonBits) - 1) / Extent.Y;
			const float ScaleZ = static_cast<float>((1 << MortonBits) - 1) / Extent.Z;

			Keys.SetNumUninitialized(ActiveCount);
			for (int32 Index = 0; Index < ActiveCount; ++Index)
			{
				const FVector3f& Position = Source.Positions[Order[Index]];
				const uint32 QX = static_cast<uint32>(FMath::Clamp((Position.X - BoundsMin.X) * ScaleX, 0.0f, static_cast<float>((1 << MortonBits) - 1)));
				const uint32 QY = static_cast<uint32>(FMath::Clamp((Position.Y - BoundsMin.Y) * ScaleY, 0.0f, static_cast<float>((1 << MortonBits) - 1)));
				const uint32 QZ = static_cast<uint32>(FMath::Clamp((Position.Z - BoundsMin.Z) * ScaleZ, 0.0f, static_cast<float>((1 << MortonBits) - 1)));
				Keys[Index] = Morton3D(QX, QY, QZ);
			}

			// Root grid: enough cells that a cell averages TargetNodeSplats.
			GridDepth = 0;
			while (GridDepth < 6)
			{
				const int64 Cells = static_cast<int64>(1) << (3 * (GridDepth + 1));
				if (Cells * Settings.TargetNodeSplats > ActiveCount * 2)
				{
					break;
				}
				++GridDepth;
			}
			NumCells = 1 << (3 * GridDepth);

			// Counting sort of the splat indices into grid cells.
			const int32 KeyShift = 63 - 3 * GridDepth;
			TArray<int32> CellCounts;
			CellCounts.Init(0, NumCells + 1);
			for (int32 Index = 0; Index < ActiveCount; ++Index)
			{
				++CellCounts[(Keys[Index] >> KeyShift) + 1];
			}
			for (int32 Cell = 0; Cell < NumCells; ++Cell)
			{
				CellCounts[Cell + 1] += CellCounts[Cell];
			}

			// Counting sort over the *active* index space, so the permutation stays
			// valid for both the order and the key array.
			TArray<int32> Permutation;
			Permutation.SetNumUninitialized(ActiveCount);
			{
				TArray<int32> Cursor = CellCounts;
				for (int32 Index = 0; Index < ActiveCount; ++Index)
				{
					const int32 Cell = static_cast<int32>(Keys[Index] >> KeyShift);
					Permutation[Cursor[Cell]++] = Index;
				}
			}

			TArray<int32> SortedOrder;
			TArray<uint64> SortedKeys;
			SortedOrder.SetNumUninitialized(ActiveCount);
			SortedKeys.SetNumUninitialized(ActiveCount);
			for (int32 Index = 0; Index < ActiveCount; ++Index)
			{
				const int32 FromIndex = Permutation[Index];
				SortedOrder[Index] = Order[FromIndex];
				SortedKeys[Index] = Keys[FromIndex];
			}

			Order = MoveTemp(SortedOrder);
			Keys = MoveTemp(SortedKeys);

			UE_LOG(LogGSStreamBuild, Log,
				TEXT("Build: %d splats in %d cells (grid depth %d), %d bytes per record"),
				ActiveCount, NumCells, GridDepth, RecordStride);

			return true;
		}

		void FBuilder::SortRange(int32 Start, int32 Count)
		{
			if (Count < 2)
			{
				return;
			}

			TArray<int32> Local;
			Local.SetNumUninitialized(Count);
			for (int32 Index = 0; Index < Count; ++Index)
			{
				Local[Index] = Index;
			}

			Local.Sort([this, Start](int32 A, int32 B)
			{
				return Keys[Start + A] < Keys[Start + B];
			});

			TArray<int32> Temporary;
			Temporary.SetNumUninitialized(Count);
			for (int32 Index = 0; Index < Count; ++Index)
			{
				Temporary[Index] = Order[Start + Local[Index]];
			}
			for (int32 Index = 0; Index < Count; ++Index)
			{
				Order[Start + Index] = Temporary[Index];
			}
		}

		void FBuilder::CollectNodes()
		{
			// Cells are independent; each is spatially sorted then recursively
			// split until a chunk fits in the target size.
			const int32 KeyShift = 63 - 3 * GridDepth;
			int32 Start = 0;
			const int32 Total = Order.Num();

			int32 CellId = 0;
			int32 CellsDone = 0;
			while (Start < Total)
			{
				const int32 Cell = static_cast<int32>(Keys[Start] >> KeyShift);
				CellId = FMath::Max(CellId, Cell);

				int32 End = Start + 1;
				while (End < Total && static_cast<int32>(Keys[End] >> KeyShift) == Cell)
				{
					++End;
				}

				const int32 Count = End - Start;
				SortRange(Start, Count);
				Recurse(Start, Count, GridDepth);

				Start = End;
				++CellsDone;

				if ((CellsDone & 1023) == 0)
				{
					UE_LOG(LogGSStreamBuild, Log, TEXT("Build: %d / %d cells, %d nodes"), CellsDone, NumCells, Nodes.Num());
				}
			}

			UE_LOG(LogGSStreamBuild, Log, TEXT("Build: %d nodes from %d splats"), Nodes.Num(), Total);
		}

		void FBuilder::Recurse(int32 Start, int32 Count, int32 Depth)
		{
			if (Count <= Settings.TargetNodeSplats || Depth >= Settings.MaxDepth + GridDepth)
			{
				EmitNode(Start, Count, Depth);
				return;
			}

			// The next three morton bits pick the octant.
			const int32 Shift = 63 - 3 * (Depth + 1);
			if (Shift < 0)
			{
				EmitNode(Start, Count, Depth);
				return;
			}

			int32 BucketCounts[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
			for (int32 Index = 0; Index < Count; ++Index)
			{
				++BucketCounts[(Keys[Start + Index] >> Shift) & 7];
			}

			int32 Largest = 0;
			for (int32 Bucket = 0; Bucket < 8; ++Bucket)
			{
				Largest = FMath::Max(Largest, BucketCounts[Bucket]);
			}

			if (Largest == Count)
			{
				// All points share the prefix (duplicates or a dense clump): fall
				// back to a median split so the recursion still terminates.
				const int32 Half = Count / 2;
				Recurse(Start, Half, Depth);
				Recurse(Start + Half, Count - Half, Depth);
				return;
			}

			int32 BucketOffsets[8];
			int32 Running = 0;
			for (int32 Bucket = 0; Bucket < 8; ++Bucket)
			{
				BucketOffsets[Bucket] = Running;
				Running += BucketCounts[Bucket];
			}

			Scratch.SetNumUninitialized(Count, EAllowShrinking::No);
			int32 Cursor[8];
			FMemory::Memcpy(Cursor, BucketOffsets, sizeof(Cursor));
			for (int32 Index = 0; Index < Count; ++Index)
			{
				const int32 Bucket = (Keys[Start + Index] >> Shift) & 7;
				Scratch[Cursor[Bucket]++] = Order[Start + Index];
			}
			FMemory::Memcpy(Order.GetData() + Start, Scratch.GetData(), sizeof(int32) * Count);

			int32 Position = Start;
			for (int32 Bucket = 0; Bucket < 8; ++Bucket)
			{
				if (BucketCounts[Bucket] > 0)
				{
					Recurse(Position, BucketCounts[Bucket], Depth + 1);
					Position += BucketCounts[Bucket];
				}
			}
		}

		void FBuilder::EmitNode(int32 Start, int32 Count, int32 Depth)
		{
			FBuildNode Node;
			Node.Start = Start;
			Node.Count = Count;
			Node.Depth = Depth;
			Node.Min = FVector3f(TNumericLimits<float>::Max());
			Node.Max = FVector3f(-TNumericLimits<float>::Max());

			for (int32 Index = Start; Index < Start + Count; ++Index)
			{
				const FVector3f& Position = Source.Positions[Order[Index]];
				Node.Min = FVector3f(
					FMath::Min(Node.Min.X, Position.X),
					FMath::Min(Node.Min.Y, Position.Y),
					FMath::Min(Node.Min.Z, Position.Z));
				Node.Max = FVector3f(
					FMath::Max(Node.Max.X, Position.X),
					FMath::Max(Node.Max.Y, Position.Y),
					FMath::Max(Node.Max.Z, Position.Z));
			}

			Nodes.Add(Node);
		}

		void FBuilder::EncodeRecord(int32 SplatIndex, uint8* Dst) const
		{
			const FVector3f& Position = Source.Positions[SplatIndex];
			const FVector3f& Scale = Source.Scales[SplatIndex];
			const FQuat4f& Rotation = Source.Orientations[SplatIndex];
			const FVector4f& Color = Source.ZeroOrderHarmonicsCoefficientsAndOpacities[SplatIndex];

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

			int32 FloatIndex = 14;
			if (RecordFlags & static_cast<uint32>(ERecordFlags::Normals))
			{
				const FVector3f& Normal = Source.Normals[SplatIndex];
				Floats[FloatIndex++] = Normal.X;
				Floats[FloatIndex++] = Normal.Y;
				Floats[FloatIndex++] = Normal.Z;
			}

			if (RecordFlags & static_cast<uint32>(ERecordFlags::MetallicRoughness))
			{
				const FVector2f& MetallicRoughness = Source.MetallicRoughness[SplatIndex];
				Floats[FloatIndex++] = MetallicRoughness.X;
				Floats[FloatIndex++] = MetallicRoughness.Y;
			}
		}

		bool FBuilder::Run(const FString& OutputPath, FBuildStats& OutStats, FString& OutError)
		{
			const double StartTime = FPlatformTime::Seconds();

			if (!BuildOrder(OutError))
			{
				return false;
			}

			CollectNodes();

			if (Nodes.Num() == 0)
			{
				OutError = TEXT("No nodes were generated");
				return false;
			}

			TUniquePtr<IFileHandle> Handle(FPlatformFileManager::Get().GetPlatformFile().OpenWrite(*OutputPath, /*bAppend*/ false, /*bAllowRead*/ true));
			if (!Handle)
			{
				OutError = FString::Printf(TEXT("Unable to open '%s' for writing"), *OutputPath);
				return false;
			}

			FHeaderDisk Header;
			FMemory::Memzero(Header);
			Header.Magic = PackMagic;
			Header.Version = PackVersion;
			Header.NumNodes = static_cast<uint32>(Nodes.Num());
			Header.MaxLevel = 0;
			Header.NodeTableOffset = HeaderSize;
			Header.TotalSplats = static_cast<uint64>(Order.Num());
			Header.Flags = RecordFlags;
			Header.Stride = static_cast<uint32>(RecordStride);
			Header.BoundsMin[0] = BoundsMin.X;
			Header.BoundsMin[1] = BoundsMin.Y;
			Header.BoundsMin[2] = BoundsMin.Z;
			Header.BoundsMax[0] = BoundsMax.X;
			Header.BoundsMax[1] = BoundsMax.Y;
			Header.BoundsMax[2] = BoundsMax.Z;

			if (!Handle->Write(reinterpret_cast<const uint8*>(&Header), sizeof(Header)))
			{
				OutError = TEXT("Failed to write the pack header");
				return false;
			}

			// Reserve the node table; it is patched once the payload offsets exist.
			TArray<FNodeEntryDisk> Table;
			Table.SetNumZeroed(Nodes.Num());
			if (!Handle->Write(reinterpret_cast<const uint8*>(Table.GetData()), Table.Num() * sizeof(FNodeEntryDisk)))
			{
				OutError = TEXT("Failed to reserve the node table");
				return false;
			}

			int32 MaxNodeSplats = 0;
			for (const FBuildNode& Node : Nodes)
			{
				MaxNodeSplats = FMath::Max(MaxNodeSplats, Node.Count);
			}

			TArray<uint8> Buffer;
			Buffer.SetNumUninitialized(MaxNodeSplats * RecordStride);

			int64 StoredSplats = 0;
			for (int32 NodeIndex = 0; NodeIndex < Nodes.Num(); ++NodeIndex)
			{
				const FBuildNode& Node = Nodes[NodeIndex];
				FNodeEntryDisk& Entry = Table[NodeIndex];

				Entry.Center[0] = (Node.Min.X + Node.Max.X) * 0.5f;
				Entry.Center[1] = (Node.Min.Y + Node.Max.Y) * 0.5f;
				Entry.Center[2] = (Node.Min.Z + Node.Max.Z) * 0.5f;

				const FVector3f HalfExtent = (Node.Max - Node.Min) * 0.5f;
				Entry.Radius = HalfExtent.Size();

				Entry.BoundsMin[0] = Node.Min.X;
				Entry.BoundsMin[1] = Node.Min.Y;
				Entry.BoundsMin[2] = Node.Min.Z;
				Entry.BoundsMax[0] = Node.Max.X;
				Entry.BoundsMax[1] = Node.Max.Y;
				Entry.BoundsMax[2] = Node.Max.Z;

				Entry.Parent = INDEX_NONE;
				Entry.FirstChild = INDEX_NONE;
				Entry.NumChildren = 0;
				Entry.Level = Node.Depth;
				Header.MaxLevel = FMath::Max(Header.MaxLevel, static_cast<uint32>(Node.Depth));

				int32 LodCount = 0;
				for (int32 Lod = 0; Lod < Settings.MaxLods; ++Lod)
				{
					const int32 Stride = 1 << Lod;
					const int32 Count = (Node.Count + Stride - 1) / Stride;

					if (Lod > 0 && Count < Settings.MinLodSplats)
					{
						break;
					}

					for (int32 Index = 0; Index < Count; ++Index)
					{
						const int32 SourceIndex = Order[Node.Start + FMath::Min(Index * Stride, Node.Count - 1)];
						EncodeRecord(SourceIndex, Buffer.GetData() + static_cast<int64>(Index) * RecordStride);
					}

					const int64 Offset = Handle->Tell();
					const int64 Bytes = static_cast<int64>(Count) * RecordStride;
					if (!Handle->Write(Buffer.GetData(), Bytes))
					{
						OutError = FString::Printf(TEXT("Failed to write node %d LOD %d"), NodeIndex, Lod);
						return false;
					}

					Entry.Lods[Lod].Offset = static_cast<uint64>(Offset);
					Entry.Lods[Lod].Count = static_cast<uint32>(Count);
					Entry.Lods[Lod].Reserved = 0;
					++LodCount;
					StoredSplats += Count;
				}

				Entry.LodCount = LodCount;
			}

			if (!Handle->Seek(HeaderSize)
				|| !Handle->Write(reinterpret_cast<const uint8*>(Table.GetData()), Table.Num() * sizeof(FNodeEntryDisk))
				|| !Handle->Seek(0)
				|| !Handle->Write(reinterpret_cast<const uint8*>(&Header), sizeof(Header)))
			{
				OutError = TEXT("Failed to patch the pack table");
				return false;
			}

			Handle->Flush(/*bFullFlush*/ true);
			OutStats.FileBytes = Handle->Size();
			Handle.Reset();

			OutStats.NodeCount = Nodes.Num();
			OutStats.SourceSplats = static_cast<int64>(Source.SplatCount);
			OutStats.KeptSplats = static_cast<int64>(Order.Num());
			OutStats.StoredSplats = StoredSplats;
			OutStats.Seconds = FPlatformTime::Seconds() - StartTime;

			UE_LOG(LogGSStreamBuild, Log,
				TEXT("Wrote %s: %d nodes, %lld splats stored (%lld kept of %lld), %.1f MB, %.2fs"),
				*OutputPath, OutStats.NodeCount, OutStats.StoredSplats, OutStats.KeptSplats, OutStats.SourceSplats,
				static_cast<double>(OutStats.FileBytes) / (1024.0 * 1024.0), OutStats.Seconds);

			return true;
		}
	}

	bool BuildPack(
		const FGaussianSplatData& Source,
		const FString& OutputPath,
		const FBuildSettings& Settings,
		FBuildStats& OutStats,
		FString& OutError)
	{
		FBuilder Builder(Source, Settings);
		return Builder.Run(OutputPath, OutStats, OutError);
	}
}
