// Copyright (c) 2026 Splat Renderer contributors.
// SPDX-License-Identifier: MIT

#include "Formats/SplatReaders.h"

#if WITH_EDITOR

#include "Formats/FormatUtils.h"
#include "GaussianData.h"
#include "Sog/SogReader.h"

#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "HAL/PlatformFileManager.h"
#include "Misc/Paths.h"

DEFINE_LOG_CATEGORY_STATIC(LogSplatLcc, Log, All);

namespace SplatFormats
{
	namespace
	{
		constexpr int32 LccRecordSize = 32;
		constexpr float Sqrt2 = 1.414213562373095f;
		constexpr float Sqrt2Inv = 0.7071067811865476f;

		struct FLccRange
		{
			FVector3f Min = FVector3f::ZeroVector;
			FVector3f Max = FVector3f::ZeroVector;
		};

		struct FLccUnitLod
		{
			int32 Points = 0;
			uint64 Offset = 0;
			int32 Size = 0;
		};

		struct FLccUnit
		{
			TArray<FLccUnitLod> Lods;
		};

		bool ReadRangeFromHandle(IFileHandle* Handle, uint64 Offset, int64 Size, TArray<uint8>& Out, FString& OutError)
		{
			if (!Handle)
			{
				OutError = TEXT("File handle is not open");
				return false;
			}

			Out.SetNumUninitialized(static_cast<int32>(Size));
			if (!Handle->Seek(static_cast<int64>(Offset)) || !Handle->Read(Out.GetData(), Size))
			{
				OutError = TEXT("Failed to read a payload range");
				return false;
			}

			return true;
		}

		bool ReadAttributeRange(const TSharedPtr<FJsonObject>& Root, const TCHAR* Name, FLccRange& Out)
		{
			const TArray<TSharedPtr<FJsonValue>>* Attributes = nullptr;
			if (!Root->TryGetArrayField(TEXT("attributes"), Attributes) || !Attributes)
			{
				return false;
			}

			for (const TSharedPtr<FJsonValue>& Value : *Attributes)
			{
				const TSharedPtr<FJsonObject> Object = Value.IsValid() ? Value->AsObject() : nullptr;
				if (!Object.IsValid())
				{
					continue;
				}

				FString AttributeName;
				if (!Object->TryGetStringField(TEXT("name"), AttributeName) || AttributeName != Name)
				{
					continue;
				}

				const TArray<TSharedPtr<FJsonValue>>* Min = nullptr;
				const TArray<TSharedPtr<FJsonValue>>* Max = nullptr;
				Object->TryGetArrayField(TEXT("min"), Min);
				Object->TryGetArrayField(TEXT("max"), Max);

				if (!Min || !Max || Min->Num() < 3 || Max->Num() < 3)
				{
					return false;
				}

				Out.Min = FVector3f(
					static_cast<float>((*Min)[0]->AsNumber()),
					static_cast<float>((*Min)[1]->AsNumber()),
					static_cast<float>((*Min)[2]->AsNumber()));
				Out.Max = FVector3f(
					static_cast<float>((*Max)[0]->AsNumber()),
					static_cast<float>((*Max)[1]->AsNumber()),
					static_cast<float>((*Max)[2]->AsNumber()));
				return true;
			}

			return false;
		}

		FQuat4f DecodeLccRotation(uint32 Packed)
		{
			const float D0 = static_cast<float>(Packed & 1023) / 1023.0f;
			const float D1 = static_cast<float>((Packed >> 10) & 1023) / 1023.0f;
			const float D2 = static_cast<float>((Packed >> 20) & 1023) / 1023.0f;
			const uint32 Index = (Packed >> 30) & 3;

			const float Qx = D0 * Sqrt2 - Sqrt2Inv;
			const float Qy = D1 * Sqrt2 - Sqrt2Inv;
			const float Qz = D2 * Sqrt2 - Sqrt2Inv;
			const float Qw = FMath::Sqrt(FMath::Max(0.0f, 1.0f - FMath::Min(1.0f, Qx * Qx + Qy * Qy + Qz * Qz)));

			float Components[4] = { Qw, Qx, Qy, Qz };
			switch (Index)
			{
			case 0: Components[0] = Qz; Components[1] = Qw; Components[2] = Qx; Components[3] = Qy; break;
			case 1: Components[0] = Qz; Components[1] = Qx; Components[2] = Qw; Components[3] = Qy; break;
			case 2: Components[0] = Qz; Components[1] = Qx; Components[2] = Qy; Components[3] = Qw; break;
			default: Components[0] = Qw; Components[1] = Qx; Components[2] = Qy; Components[3] = Qz; break;
			}

			// Components are (w, x, y, z).
			FQuat4f Rotation(Components[1], Components[2], Components[3], Components[0]);
			Rotation.Normalize();
			return Rotation;
		}

		bool DecodeLccV1(const FString& MetaPath, const FLccOptions& Options, FLccResult& OutInfo, FGaussianSplatData& Out, FString& OutError)
		{
			TSharedPtr<FJsonObject> Root;
			if (!LoadJsonFile(MetaPath, Root, OutError))
			{
				return false;
			}

			FLccRange ScaleRange;
			if (!ReadAttributeRange(Root, TEXT("scale"), ScaleRange))
			{
				OutError = TEXT("meta.lcc is missing the 'scale' attribute range.");
				return false;
			}

			int32 TotalLevels = 1;
			Root->TryGetNumberField(TEXT("totalLevel"), TotalLevels);
			TotalLevels = FMath::Max(TotalLevels, 1);

			const FString Folder = FPaths::GetPath(MetaPath);
			const FString IndexPath = FPaths::Combine(Folder, TEXT("index.bin"));
			const FString DataPath = FPaths::Combine(Folder, TEXT("data.bin"));

			TArray<uint8> IndexBytes;
			if (!LoadFileBytes(IndexPath, IndexBytes, OutError))
			{
				return false;
			}

			const FByteReader IndexReader(IndexBytes.GetData(), IndexBytes.Num());
			const int64 UnitStride = 4 + static_cast<int64>(TotalLevels) * 16;

			TArray<FLccUnit> Units;
			for (int64 Offset = 0; Offset + UnitStride <= IndexReader.GetSize(); Offset += UnitStride)
			{
				FLccUnit Unit;
				Unit.Lods.SetNum(TotalLevels);

				for (int32 Level = 0; Level < TotalLevels; ++Level)
				{
					const int64 LodOffset = Offset + 4 + static_cast<int64>(Level) * 16;
					FLccUnitLod& Lod = Unit.Lods[Level];
					Lod.Points = FMath::Max(IndexReader.ReadI32(LodOffset), 0);
					Lod.Offset = IndexReader.ReadU64(LodOffset + 4);
					Lod.Size = IndexReader.ReadI32(LodOffset + 12);
				}

				Units.Add(MoveTemp(Unit));
			}

			if (Units.Num() == 0)
			{
				OutError = TEXT("index.bin contains no units.");
				return false;
			}

			TArray<int32> LevelSplats;
			LevelSplats.SetNumZeroed(TotalLevels);
			for (const FLccUnit& Unit : Units)
			{
				for (int32 Level = 0; Level < TotalLevels; ++Level)
				{
					LevelSplats[Level] += Unit.Lods[Level].Points;
				}
			}

			int32 Level = Options.RequestedLod;
			if (Level < 0 || Level >= TotalLevels)
			{
				int32 Best = INDEX_NONE;
				int32 BestCount = 0;
				int32 Smallest = INDEX_NONE;
				int32 SmallestCount = MAX_int32;
				for (int32 Candidate = 0; Candidate < TotalLevels; ++Candidate)
				{
					const int32 Count = LevelSplats[Candidate];
					if (Count <= 0)
					{
						continue;
					}

					if (Count <= Options.MaxSplats && Count > BestCount)
					{
						Best = Candidate;
						BestCount = Count;
					}

					if (Count < SmallestCount)
					{
						Smallest = Candidate;
						SmallestCount = Count;
					}
				}

				Level = Best != INDEX_NONE ? Best : Smallest;
			}

			if (Level == INDEX_NONE || LevelSplats[Level] <= 0)
			{
				OutError = TEXT("The selected LCC level contains no splats.");
				return false;
			}

			const int32 Total = LevelSplats[Level];
			TUniquePtr<IFileHandle> DataHandle(FPlatformFileManager::Get().GetPlatformFile().OpenRead(*DataPath));
			if (!DataHandle)
			{
				OutError = FString::Printf(TEXT("Unable to open '%s'"), *DataPath);
				return false;
			}

			Out.Empty();
			Out.bHasNormals = false;
			Out.bHasHighOrderSH = false;
			Out.bHasMetallicRoughness = false;
			Out.Resize(static_cast<uint32>(Total));

			TArray<uint8> Payload;
			int32 Written = 0;

			for (const FLccUnit& Unit : Units)
			{
				const FLccUnitLod& Lod = Unit.Lods[Level];
				if (Lod.Points <= 0)
				{
					continue;
				}

				if (!ReadRangeFromHandle(DataHandle.Get(), Lod.Offset, static_cast<int64>(Lod.Points) * LccRecordSize, Payload, OutError))
				{
					return false;
				}

				const FByteReader Record(Payload.GetData(), Payload.Num());
				for (int32 Index = 0; Index < Lod.Points; ++Index)
				{
					if (Written >= Total)
					{
						OutError = TEXT("data.bin holds more splats than index.bin declares.");
						return false;
					}

					const int64 Base = static_cast<int64>(Index) * LccRecordSize;
					const int32 Target = Written++;

					Out.Positions[Target] = FVector3f(
						Record.ReadF32(Base + 0),
						Record.ReadF32(Base + 4),
						Record.ReadF32(Base + 8));

					Out.ZeroOrderHarmonicsCoefficientsAndOpacities[Target] = FVector4f(
						static_cast<float>(Record.ReadU8(Base + 12)) / 255.0f,
						static_cast<float>(Record.ReadU8(Base + 13)) / 255.0f,
						static_cast<float>(Record.ReadU8(Base + 14)) / 255.0f,
						static_cast<float>(Record.ReadU8(Base + 15)) / 255.0f);

					Out.Scales[Target] = FVector3f(
						FMath::Lerp(ScaleRange.Min.X, ScaleRange.Max.X, static_cast<float>(Record.ReadU16(Base + 16)) / 65535.0f),
						FMath::Lerp(ScaleRange.Min.Y, ScaleRange.Max.Y, static_cast<float>(Record.ReadU16(Base + 18)) / 65535.0f),
						FMath::Lerp(ScaleRange.Min.Z, ScaleRange.Max.Z, static_cast<float>(Record.ReadU16(Base + 20)) / 65535.0f));

					const uint32 Packed = static_cast<uint32>(Record.ReadU16(Base + 22))
						| (static_cast<uint32>(Record.ReadU16(Base + 24)) << 16);
					Out.Orientations[Target] = DecodeLccRotation(Packed);
				}
			}

			if (Written != Total)
			{
				OutError = FString::Printf(TEXT("LCC decoded %d splats, expected %d."), Written, Total);
				return false;
			}

			Out.SplatCount = static_cast<uint32>(Total);
			Out.RecalculateBounds();

			OutInfo.Level = Level;
			OutInfo.LevelCount = TotalLevels;
			OutInfo.LevelSplats = MoveTemp(LevelSplats);

			UE_LOG(LogSplatLcc, Log, TEXT("LCC: level %d of %d, %d splats"), Level, TotalLevels, Total);
			return true;
		}

		void CollectLcc2Refs(
			const TSharedPtr<FJsonObject>& Node,
			int32 Depth,
			int32 TargetDepth,
			TArray<TSharedPtr<FJsonObject>>& OutRefs)
		{
			if (!Node.IsValid())
			{
				return;
			}

			if (Depth == TargetDepth)
			{
				const TSharedPtr<FJsonObject>* Data = nullptr;
				const TSharedPtr<FJsonObject>* Main = nullptr;
				if (Node->TryGetObjectField(TEXT("data"), Data) && Data
					&& (*Data)->TryGetObjectField(TEXT("3dgs"), Main) && Main)
				{
					OutRefs.Add(*Main);
				}
				return;
			}

			const TArray<TSharedPtr<FJsonValue>>* ChildArray = nullptr;
			if (Node->TryGetArrayField(TEXT("child"), ChildArray) && ChildArray)
			{
				for (const TSharedPtr<FJsonValue>& Child : *ChildArray)
				{
					CollectLcc2Refs(Child.IsValid() ? Child->AsObject() : nullptr, Depth + 1, TargetDepth, OutRefs);
				}
				return;
			}

			const TSharedPtr<FJsonObject>* ChildObject = nullptr;
			if (Node->TryGetObjectField(TEXT("child"), ChildObject) && ChildObject)
			{
				for (const auto& Pair : (*ChildObject)->Values)
				{
					const TSharedPtr<FJsonObject> Child = Pair.Value.IsValid() ? Pair.Value->AsObject() : nullptr;
					CollectLcc2Refs(Child, Depth + 1, TargetDepth, OutRefs);
				}
			}
		}

		bool DecodeLcc2(const FString& MetaPath, const FLccOptions& Options, FLccResult& OutInfo, FGaussianSplatData& Out, FString& OutError)
		{
			TSharedPtr<FJsonObject> Root;
			if (!LoadJsonFile(MetaPath, Root, OutError))
			{
				return false;
			}

			const TSharedPtr<FJsonObject>* RootNode = nullptr;
			if (!Root->TryGetObjectField(TEXT("root"), RootNode) || !RootNode)
			{
				OutError = TEXT("meta.lcc2 has no root node.");
				return false;
			}

			int32 TotalLevels = 1;
			if (!Root->TryGetNumberField(TEXT("totalLevels"), TotalLevels))
			{
				Root->TryGetNumberField(TEXT("lod_level"), TotalLevels);
			}
			TotalLevels = FMath::Max(TotalLevels, 1);

			TArray<int32> LevelSplats;
			const TArray<TSharedPtr<FJsonValue>>* LodSplats = nullptr;
			if (Root->TryGetArrayField(TEXT("lodSplats"), LodSplats) && LodSplats)
			{
				for (const TSharedPtr<FJsonValue>& Value : *LodSplats)
				{
					LevelSplats.Add(static_cast<int32>(Value->AsNumber()));
				}
			}

			const TArray<TSharedPtr<FJsonValue>>* SplatFiles = nullptr;
			if (!Root->TryGetArrayField(TEXT("splatFiles"), SplatFiles) || !SplatFiles || SplatFiles->Num() == 0)
			{
				Root->TryGetArrayField(TEXT("files"), SplatFiles);
			}

			if (!SplatFiles || SplatFiles->Num() == 0)
			{
				OutError = TEXT("meta.lcc2 lists no splat files.");
				return false;
			}

			FString SplatType = TEXT(".sog");
			Root->TryGetStringField(TEXT("splatType"), SplatType);

			int32 Level = Options.RequestedLod;
			if (Level < 0 || Level >= TotalLevels)
			{
				Level = 0;
				for (int32 Candidate = 0; Candidate < LevelSplats.Num(); ++Candidate)
				{
					if (LevelSplats[Candidate] > 0 && LevelSplats[Candidate] <= Options.MaxSplats)
					{
						Level = Candidate;
					}
				}
			}

			const int32 TargetDepth = FMath::Max(TotalLevels - Level - 1, 0);

			TArray<TSharedPtr<FJsonObject>> Refs;
			CollectLcc2Refs(*RootNode, 0, TargetDepth, Refs);

			if (Refs.Num() == 0)
			{
				OutError = FString::Printf(TEXT("LCC2 level %d references no chunks."), Level);
				return false;
			}

			const FString Folder = FPaths::GetPath(MetaPath);
			const bool bSpzChunks = SplatType.Equals(TEXT(".spz"), ESearchCase::IgnoreCase);

			// Chunks are appended into flat arrays first: FGaussianSplatData::Resize
			// clears existing rows, so it can only be called once at the end.
			TArray<FVector3f> Positions;
			TArray<FVector3f> Scales;
			TArray<FQuat4f> Orientations;
			TArray<FVector4f> Colors;

			for (const TSharedPtr<FJsonObject>& Ref : Refs)
			{
				int32 Start = 0;
				Ref->TryGetNumberField(TEXT("start"), Start);

				int32 Count = -1;
				Ref->TryGetNumberField(TEXT("count"), Count);

				int32 FileIndex = INDEX_NONE;
				if (!Ref->TryGetNumberField(TEXT("name"), FileIndex))
				{
					FString NameString;
					if (Ref->TryGetStringField(TEXT("name"), NameString))
					{
						FileIndex = FCString::Atoi(*NameString);
					}
				}

				if (FileIndex < 0 || FileIndex >= SplatFiles->Num())
				{
					continue;
				}

				const FString ChunkPath = FPaths::Combine(Folder, (*SplatFiles)[FileIndex]->AsString());

				if (bSpzChunks || ChunkPath.EndsWith(TEXT(".spz"), ESearchCase::IgnoreCase))
				{
					FGaussianSplatData Chunk;
					FString ChunkError;
					if (!ReadSpz(ChunkPath, Chunk, ChunkError))
					{
						OutError = FString::Printf(TEXT("LCC2 chunk '%s': %s"), *ChunkPath, *ChunkError);
						return false;
					}

					const int32 ChunkCount = static_cast<int32>(Chunk.SplatCount);
					Start = FMath::Clamp(Start, 0, ChunkCount);
					const int32 Take = Count < 0 ? ChunkCount - Start : FMath::Min(Count, ChunkCount - Start);
					if (Take <= 0)
					{
						continue;
					}

					Positions.Append(Chunk.Positions.GetData() + Start, Take);
					Scales.Append(Chunk.Scales.GetData() + Start, Take);
					Orientations.Append(Chunk.Orientations.GetData() + Start, Take);
					Colors.Append(Chunk.ZeroOrderHarmonicsCoefficientsAndOpacities.GetData() + Start, Take);
				}
				else
				{
					FSogMeta SogMeta;
					FString SogError;
					if (!SplatRendererSog::ReadMeta(ChunkPath, SogMeta, SogError))
					{
						OutError = FString::Printf(TEXT("LCC2 chunk '%s': %s"), *ChunkPath, *SogError);
						return false;
					}

					FSogSplatArrays Arrays;
					if (!SplatRendererSog::ReadSplats(ChunkPath, SogMeta, Arrays, SogError))
					{
						OutError = FString::Printf(TEXT("LCC2 chunk '%s': %s"), *ChunkPath, *SogError);
						return false;
					}

					const int32 ChunkCount = Arrays.Positions.Num();
					Start = FMath::Clamp(Start, 0, ChunkCount);
					const int32 Take = Count < 0 ? ChunkCount - Start : FMath::Min(Count, ChunkCount - Start);
					if (Take <= 0)
					{
						continue;
					}

					Positions.Append(Arrays.Positions.GetData() + Start, Take);
					Scales.Append(Arrays.Scales.GetData() + Start, Take);
					Orientations.Append(Arrays.Orientations.GetData() + Start, Take);

					// SOG stores gamma space colour; the renderer wants linear.
					for (int32 Index = 0; Index < Take; ++Index)
					{
						const FVector4f& Source = Arrays.ColorsAndOpacities[Start + Index];
						Colors.Add(FVector4f(
							FMath::Pow(FMath::Max(Source.X, 0.0f), 2.2f),
							FMath::Pow(FMath::Max(Source.Y, 0.0f), 2.2f),
							FMath::Pow(FMath::Max(Source.Z, 0.0f), 2.2f),
							FMath::Clamp(Source.W, 0.0f, 1.0f)));
					}
				}
			}

			const int32 Total = Positions.Num();
			if (Total <= 0)
			{
				OutError = TEXT("LCC2 chunks did not yield any splats.");
				return false;
			}

			Out.Empty();
			Out.bHasNormals = false;
			Out.bHasHighOrderSH = false;
			Out.bHasMetallicRoughness = false;
			Out.Positions = MoveTemp(Positions);
			Out.Scales = MoveTemp(Scales);
			Out.Orientations = MoveTemp(Orientations);
			Out.ZeroOrderHarmonicsCoefficientsAndOpacities = MoveTemp(Colors);

			Out.SplatCount = static_cast<uint32>(Total);
			Out.RecalculateBounds();

			OutInfo.Level = Level;
			OutInfo.LevelCount = TotalLevels;
			OutInfo.LevelSplats = MoveTemp(LevelSplats);

			UE_LOG(LogSplatLcc, Log, TEXT("LCC2: level %d of %d, %d splats from %d chunks"),
				Level, TotalLevels, Total, Refs.Num());
			return true;
		}
	}

	bool ReadLcc(const FString& Path, const FLccOptions& Options, FLccResult& OutInfo, FGaussianSplatData& Out, FString& OutError)
	{
		const FString Lower = Path.ToLower();

		if (Lower.EndsWith(TEXT(".lcc2")))
		{
			return DecodeLcc2(Path, Options, OutInfo, Out, OutError);
		}

		if (Lower.EndsWith(TEXT(".lcc")))
		{
			return DecodeLccV1(Path, Options, OutInfo, Out, OutError);
		}

		// The user may have picked any file inside the bundle folder.
		const FString Folder = FPaths::GetPath(Path);
		if (FPaths::FileExists(FPaths::Combine(Folder, TEXT("meta.lcc"))))
		{
			return DecodeLccV1(FPaths::Combine(Folder, TEXT("meta.lcc")), Options, OutInfo, Out, OutError);
		}

		if (FPaths::FileExists(FPaths::Combine(Folder, TEXT("meta.lcc2"))))
		{
			return DecodeLcc2(FPaths::Combine(Folder, TEXT("meta.lcc2")), Options, OutInfo, Out, OutError);
		}

		OutError = TEXT("Not an LCC bundle: expected meta.lcc or meta.lcc2 next to the file.");
		return false;
	}
}

#endif // WITH_EDITOR
