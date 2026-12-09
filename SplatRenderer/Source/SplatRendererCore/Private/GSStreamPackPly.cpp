// Copyright (c) 2026 Splat Renderer contributors.
// SPDX-License-Identifier: MIT
//
// Streaming pack builder: turns a binary PLY into a .gsp without holding the
// scene in memory. One pass for bounds, one pass that spills packed records into
// per-cell files, then one pass per cell to sort, split and emit LODs.

#include "GSStreamPackBuilder.h"

#include "GSStreamPack.h"
#include "GSStreamPackFormat.h"

#include "HAL/FileManager.h"
#include "HAL/PlatformFileManager.h"
#include "HAL/PlatformTime.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

DEFINE_LOG_CATEGORY_STATIC(LogGSStreamPly, Log, All);

namespace SplatStream
{
	namespace
	{
		using namespace Detail;

		constexpr float SHC0 = 0.28209479177387814f;
		constexpr int32 CellBatchBytes = 1 << 20;      // flush one cell at 1 MB
		constexpr int64 TotalBatchBytes = 256 << 20;   // flush everything at 256 MB
		constexpr int64 MaxCellBytes = 1ll << 30;      // refuse cells above 1 GB

		struct FPlyProperty
		{
			FString Name;
			int32 Offset = 0;
			int32 Size = 0;
			bool bFloat = false;
		};

		struct FPlyLayout
		{
			int64 VertexCount = 0;
			int64 DataOffset = 0;
			int32 Stride = 0;
			TArray<FPlyProperty> Properties;

			const FPlyProperty* Find(const TCHAR* Name) const
			{
				for (const FPlyProperty& Property : Properties)
				{
					if (Property.Name == Name)
					{
						return &Property;
					}
				}
				return nullptr;
			}
		};

		int32 PropertySizeFor(const FString& Type, bool& bOutIsFloat)
		{
			bOutIsFloat = false;

			if (Type == TEXT("float") || Type == TEXT("float32")) { bOutIsFloat = true; return 4; }
			if (Type == TEXT("uchar") || Type == TEXT("uint8")) { return 1; }
			if (Type == TEXT("char") || Type == TEXT("int8")) { return 1; }

			return 0;
		}

		bool ParsePlyLayout(const FString& Path, FPlyLayout& Out, FString& OutError)
		{
			TUniquePtr<IFileHandle> Handle(FPlatformFileManager::Get().GetPlatformFile().OpenRead(*Path));
			if (!Handle)
			{
				OutError = FString::Printf(TEXT("Unable to open '%s'"), *Path);
				return false;
			}

			const int64 FileSize = Handle->Size();
			const int64 Probe = FMath::Min<int64>(FileSize, 1 << 20);

			TArray<uint8> Head;
			Head.SetNumUninitialized(static_cast<int32>(Probe));
			if (!Handle->Read(Head.GetData(), Probe))
			{
				OutError = TEXT("Failed to read the PLY header");
				return false;
			}

			int32 HeaderEnd = INDEX_NONE;
			for (int32 Index = 0; Index + 10 <= Head.Num(); ++Index)
			{
				if (FMemory::Memcmp(Head.GetData() + Index, "end_header", 10) == 0)
				{
					HeaderEnd = Index + 10;
					break;
				}
			}

			if (HeaderEnd == INDEX_NONE)
			{
				OutError = TEXT("PLY header is missing 'end_header'");
				return false;
			}

			// Skip the rest of the end_header line (handles \n and \r\n).
			while (HeaderEnd < Head.Num() && Head[HeaderEnd] != '\n')
			{
				++HeaderEnd;
			}
			Out.DataOffset = HeaderEnd + 1;

			FString Text;
			FFileHelper::BufferToString(Text, Head.GetData(), HeaderEnd);

			TArray<FString> Lines;
			Text.ParseIntoArrayLines(Lines, /*CullEmpty*/ true);

			bool bInVertexElement = false;
			bool bSawVertex = false;
			int32 Offset = 0;

			for (const FString& Raw : Lines)
			{
				const FString Line = Raw.TrimStartAndEnd();

				if (Line.Equals(TEXT("end_header"), ESearchCase::IgnoreCase))
				{
					break;
				}

				if (Line.StartsWith(TEXT("format ")))
				{
					if (!Line.Contains(TEXT("binary_little_endian")))
					{
						OutError = FString::Printf(
							TEXT("PLY format '%s' is not supported by the streaming packer; ")
							TEXT("export as binary_little_endian or import the file as an asset instead."), *Line);
						return false;
					}
					continue;
				}

				if (Line.StartsWith(TEXT("element ")))
				{
					TArray<FString> Parts;
					Line.ParseIntoArrayWS(Parts);

					bInVertexElement = Parts.Num() >= 3 && Parts[1] == TEXT("vertex");
					if (bInVertexElement)
					{
						Out.VertexCount = FCString::Atoi64(*Parts[2]);
						bSawVertex = true;
					}
					continue;
				}

				if (!bInVertexElement || !Line.StartsWith(TEXT("property ")))
				{
					continue;
				}

				TArray<FString> Parts;
				Line.ParseIntoArrayWS(Parts);
				if (Parts.Num() < 3)
				{
					continue;
				}

				if (Parts[1] == TEXT("list"))
				{
					OutError = TEXT("PLY vertex element contains a list property, which is not supported");
					return false;
				}

				bool bIsFloat = false;
				const int32 Size = PropertySizeFor(Parts[1], bIsFloat);
				if (Size == 0)
				{
					OutError = FString::Printf(TEXT("Unsupported PLY property type '%s'"), *Parts[1]);
					return false;
				}

				FPlyProperty Property;
				Property.Name = Parts[2];
				Property.Offset = Offset;
				Property.Size = Size;
				Property.bFloat = bIsFloat;
				Out.Properties.Add(Property);
				Offset += Size;
			}

			if (!bSawVertex || Out.VertexCount <= 0)
			{
				OutError = TEXT("PLY contains no vertex element");
				return false;
			}

			Out.Stride = Offset;
			if (Out.Stride <= 0)
			{
				OutError = TEXT("PLY vertex element has no properties");
				return false;
			}

			if (Out.DataOffset + Out.VertexCount * Out.Stride > FileSize)
			{
				OutError = FString::Printf(
					TEXT("PLY is truncated: header says %lld vertices of %d bytes, file holds %lld bytes"),
					Out.VertexCount, Out.Stride, FileSize);
				return false;
			}

			return true;
		}

		struct FVertexDecoder
		{
			const FPlyLayout* Layout = nullptr;
			int32 Position[3] = { -1, -1, -1 };
			int32 Scale[3] = { -1, -1, -1 };
			int32 Rotation[4] = { -1, -1, -1, -1 };
			int32 Alpha = -1;
			int32 Color[3] = { -1, -1, -1 };
			bool bDcColor = false;
			bool bAlphaIsFloat = false;

			bool IsValid() const
			{
				return Position[0] >= 0 && Position[1] >= 0 && Position[2] >= 0
					&& Scale[0] >= 0 && Scale[1] >= 0 && Scale[2] >= 0
					&& Rotation[0] >= 0 && Rotation[1] >= 0 && Rotation[2] >= 0 && Rotation[3] >= 0
					&& Alpha >= 0
					&& Color[0] >= 0 && Color[1] >= 0 && Color[2] >= 0;
			}

			float ReadFloat(const uint8* Record, int32 OffsetKey) const
			{
				float Value = 0.0f;
				FMemory::Memcpy(&Value, Record + OffsetKey, sizeof(float));
				return Value;
			}

			float ReadScalar(const uint8* Record, int32 OffsetKey, bool bIsFloat) const
			{
				if (bIsFloat)
				{
					return ReadFloat(Record, OffsetKey);
				}
				return Record[OffsetKey];
			}
		};

		bool MakeDecoder(const FPlyLayout& Layout, FVertexDecoder& Out, FString& OutError)
		{
			Out.Layout = &Layout;

			auto OffsetOf = [&Layout](const TCHAR* Name) -> int32
			{
				const FPlyProperty* Property = Layout.Find(Name);
				return Property ? Property->Offset : -1;
			};

			auto FloatOf = [&Layout](const TCHAR* Name) -> bool
			{
				const FPlyProperty* Property = Layout.Find(Name);
				return Property && Property->bFloat;
			};

			Out.Position[0] = OffsetOf(TEXT("x"));
			Out.Position[1] = OffsetOf(TEXT("y"));
			Out.Position[2] = OffsetOf(TEXT("z"));
			Out.Scale[0] = OffsetOf(TEXT("scale_0"));
			Out.Scale[1] = OffsetOf(TEXT("scale_1"));
			Out.Scale[2] = OffsetOf(TEXT("scale_2"));
			Out.Rotation[0] = OffsetOf(TEXT("rot_0"));
			Out.Rotation[1] = OffsetOf(TEXT("rot_1"));
			Out.Rotation[2] = OffsetOf(TEXT("rot_2"));
			Out.Rotation[3] = OffsetOf(TEXT("rot_3"));
			Out.Alpha = OffsetOf(TEXT("opacity"));
			Out.bAlphaIsFloat = FloatOf(TEXT("opacity"));

			if (OffsetOf(TEXT("f_dc_0")) >= 0)
			{
				Out.bDcColor = true;
				Out.Color[0] = OffsetOf(TEXT("f_dc_0"));
				Out.Color[1] = OffsetOf(TEXT("f_dc_1"));
				Out.Color[2] = OffsetOf(TEXT("f_dc_2"));
			}
			else
			{
				Out.bDcColor = false;
				Out.Color[0] = OffsetOf(TEXT("red"));
				Out.Color[1] = OffsetOf(TEXT("green"));
				Out.Color[2] = OffsetOf(TEXT("blue"));
			}

			if (!Out.IsValid())
			{
				OutError = TEXT("PLY is missing required 3DGS attributes (position, scale_0..2, rot_0..3, opacity, colour)");
				return false;
			}

			return true;
		}

		float SwizzleComponent(float X, float Y, float Z, int32 Axis)
		{
			switch (Axis)
			{
			case 0: return X;
			case 1: return Y;
			case 2: return Z;
			case 3: return -X;
			case 4: return -Y;
			default: return -Z;
			}
		}

		FVector3f ApplySwizzle(float X, float Y, float Z, const int32 Swizzle[3])
		{
			return FVector3f(
				SwizzleComponent(X, Y, Z, Swizzle[0]),
				SwizzleComponent(X, Y, Z, Swizzle[1]),
				SwizzleComponent(X, Y, Z, Swizzle[2]));
		}

		/** Scales are unsigned, so the swizzle picks the axis and drops the sign. */
		FVector3f ApplySwizzleAbs(float X, float Y, float Z, const int32 Swizzle[3])
		{
			auto Pick = [X, Y, Z](int32 Axis)
			{
				switch (Axis % 3)
				{
				case 0: return X;
				case 1: return Y;
				default: return Z;
				}
			};

			return FVector3f(Pick(Swizzle[0]), Pick(Swizzle[1]), Pick(Swizzle[2]));
		}

		void DecodeRecord(const uint8* Source, const FVertexDecoder& Decoder, const FStreamTransform& Transform, uint8* Out)
		{
			const float ScaleFactor = Transform.ScaleFactor;

			const float X = Decoder.ReadFloat(Source, Decoder.Position[0]);
			const float Y = Decoder.ReadFloat(Source, Decoder.Position[1]);
			const float Z = Decoder.ReadFloat(Source, Decoder.Position[2]);
			const FVector3f Position = ApplySwizzle(X, Y, Z, Transform.Swizzle) * ScaleFactor;

			const FVector3f Scale = ApplySwizzleAbs(
				FMath::Exp(Decoder.ReadFloat(Source, Decoder.Scale[0])),
				FMath::Exp(Decoder.ReadFloat(Source, Decoder.Scale[1])),
				FMath::Exp(Decoder.ReadFloat(Source, Decoder.Scale[2])),
				Transform.Swizzle) * ScaleFactor;

			// PLY stores rotation as (w, x, y, z).
			FQuat4f Rotation(
				Decoder.ReadFloat(Source, Decoder.Rotation[1]),
				Decoder.ReadFloat(Source, Decoder.Rotation[2]),
				Decoder.ReadFloat(Source, Decoder.Rotation[3]),
				Decoder.ReadFloat(Source, Decoder.Rotation[0]));
			Rotation.Normalize();

			FVector4f Color;
			for (int32 Channel = 0; Channel < 3; ++Channel)
			{
				float Value = Decoder.bDcColor
					? Decoder.ReadFloat(Source, Decoder.Color[Channel]) * SHC0 + 0.5f
					: static_cast<float>(Source[Decoder.Color[Channel]]) / 255.0f;

				if (Transform.bGammaCorrection)
				{
					Value = FMath::Pow(FMath::Max(Value, 0.0f), 2.2f);
				}

				Color[Channel] = FMath::Max(Value, 0.0f);
			}

			const float RawOpacity = Decoder.ReadScalar(Source, Decoder.Alpha, Decoder.bAlphaIsFloat);
			Color.W = Transform.bOpacityAsAlpha
				? FMath::Clamp(RawOpacity, 0.0f, 1.0f)
				: FMath::Clamp(1.0f / (1.0f + FMath::Exp(-RawOpacity)), 0.0f, 1.0f);

			WriteRecord(Out, Position, Scale, Rotation, Color);
		}

		class FStreamPacker
		{
		public:
			bool Run(const FString& PlyPath, const FString& OutputPath, const FBuildSettings& InSettings,
				const FStreamTransform& InTransform, FBuildStats& OutStats, FString& OutError);

		private:
			bool ComputeBounds(const FString& PlyPath, FString& OutError);
			bool BucketCells(const FString& PlyPath, const FString& CellDir, FString& OutError);
			bool ProcessCells(const FString& CellDir, FString& OutError);
			bool OpenOutput(const FString& OutputPath, FString& OutError);
			bool AppendNode(int32 Start, int32 Count, int32 Depth, FString& OutError);
			void Recurse(int32 Start, int32 Count, int32 Depth, FString& OutError);
			void SortRange(int32 Start, int32 Count);

		private:
			FPlyLayout Layout;
			FVertexDecoder Decoder;
			FBuildSettings Settings;
			FStreamTransform Transform;

			FVector3f BoundsMin = FVector3f::ZeroVector;
			FVector3f BoundsMax = FVector3f::ZeroVector;
			FVector3f Extent = FVector3f::OneVector;
			FVector3f InvExtent = FVector3f::OneVector;

			int32 GridDepth = 0;
			int32 NumCells = 0;

			// Per-cell working set.
			TArray<uint8> Records;   // packed 56 byte records
			TArray<uint64> Keys;
			TArray<int32> Order;
			TArray<int32> Scratch;

			// Output.
			TUniquePtr<IFileHandle> Output;
			TArray<FNodeEntryDisk> Entries;
			int64 TotalStored = 0;
			int32 ReservedNodes = 0;
		};

		bool FStreamPacker::ComputeBounds(const FString& PlyPath, FString& OutError)
		{
			TUniquePtr<IFileHandle> Handle(FPlatformFileManager::Get().GetPlatformFile().OpenRead(*PlyPath));
			if (!Handle || !Handle->Seek(Layout.DataOffset))
			{
				OutError = TEXT("Failed to seek to the PLY vertex data");
				return false;
			}

			const int64 BatchRecords = FMath::Max<int64>(1, (4 << 20) / Layout.Stride);
			TArray<uint8> Buffer;
			Buffer.SetNumUninitialized(static_cast<int32>(BatchRecords * Layout.Stride));

			BoundsMin = FVector3f(TNumericLimits<float>::Max());
			BoundsMax = FVector3f(-TNumericLimits<float>::Max());
			int64 Remaining = Layout.VertexCount;
			int64 NonFinite = 0;

			while (Remaining > 0)
			{
				const int64 Count = FMath::Min(Remaining, BatchRecords);
				if (!Handle->Read(Buffer.GetData(), Count * Layout.Stride))
				{
					OutError = TEXT("Failed to read PLY vertex data");
					return false;
				}

				const uint8* Record = Buffer.GetData();
				for (int64 Index = 0; Index < Count; ++Index, Record += Layout.Stride)
				{
					const FVector3f Position = ApplySwizzle(
						Decoder.ReadFloat(Record, Decoder.Position[0]),
						Decoder.ReadFloat(Record, Decoder.Position[1]),
						Decoder.ReadFloat(Record, Decoder.Position[2]),
						Transform.Swizzle) * Transform.ScaleFactor;

					if (!FMath::IsFinite(Position.X) || !FMath::IsFinite(Position.Y) || !FMath::IsFinite(Position.Z))
					{
						++NonFinite;
						continue;
					}

					BoundsMin = FVector3f(
						FMath::Min(BoundsMin.X, Position.X),
						FMath::Min(BoundsMin.Y, Position.Y),
						FMath::Min(BoundsMin.Z, Position.Z));
					BoundsMax = FVector3f(
						FMath::Max(BoundsMax.X, Position.X),
						FMath::Max(BoundsMax.Y, Position.Y),
						FMath::Max(BoundsMax.Z, Position.Z));
				}

				Remaining -= Count;
			}

			if (NonFinite > 0)
			{
				UE_LOG(LogGSStreamPly, Warning, TEXT("%lld vertices have non finite positions and were skipped"), NonFinite);
			}

			Extent = BoundsMax - BoundsMin;
			for (int32 Axis = 0; Axis < 3; ++Axis)
			{
				if (Extent[Axis] <= KINDA_SMALL_NUMBER)
				{
					Extent[Axis] = 1.0f;
					BoundsMin[Axis] -= 0.5f;
					BoundsMax[Axis] += 0.5f;
				}
				InvExtent[Axis] = 1.0f / Extent[Axis];
			}

			return true;
		}

		bool FStreamPacker::BucketCells(const FString& PlyPath, const FString& CellDir, FString& OutError)
		{
			IFileManager::Get().MakeDirectory(*CellDir, true);

			TUniquePtr<IFileHandle> Handle(FPlatformFileManager::Get().GetPlatformFile().OpenRead(*PlyPath));
			if (!Handle || !Handle->Seek(Layout.DataOffset))
			{
				OutError = TEXT("Failed to seek to the PLY vertex data");
				return false;
			}

			const int64 BatchRecords = FMath::Max<int64>(1, (4 << 20) / Layout.Stride);
			TArray<uint8> Buffer;
			Buffer.SetNumUninitialized(static_cast<int32>(BatchRecords * Layout.Stride));

			TMap<int32, TArray<uint8>> CellBuffers;
			int64 BufferedBytes = 0;
			const int32 KeyShift = 63 - 3 * GridDepth;

			auto FlushCell = [&](int32 Cell) -> bool
			{
				TArray<uint8>* Pending = CellBuffers.Find(Cell);
				if (!Pending || Pending->Num() == 0)
				{
					return true;
				}

				const FString CellPath = FPaths::Combine(CellDir, FString::Printf(TEXT("%05d.bin"), Cell));
				TUniquePtr<IFileHandle> CellFile(FPlatformFileManager::Get().GetPlatformFile().OpenWrite(*CellPath, /*bAppend*/ true));
				if (!CellFile)
				{
					OutError = FString::Printf(TEXT("Unable to open cell file '%s'"), *CellPath);
					return false;
				}

				const bool bWritten = CellFile->Write(Pending->GetData(), Pending->Num());
				BufferedBytes -= Pending->Num();
				Pending->Reset();
				return bWritten;
			};

			int64 Remaining = Layout.VertexCount;
			int64 Dropped = 0;
			while (Remaining > 0)
			{
				const int64 Count = FMath::Min(Remaining, BatchRecords);
				if (!Handle->Read(Buffer.GetData(), Count * Layout.Stride))
				{
					OutError = TEXT("Failed to read PLY vertex data");
					return false;
				}

				const uint8* Record = Buffer.GetData();
				for (int64 Index = 0; Index < Count; ++Index, Record += Layout.Stride)
				{
					uint8 Packed[RecordLayout::BaseStride];
					DecodeRecord(Record, Decoder, Transform, Packed);

					float PackedAlpha = 1.0f;
					FMemory::Memcpy(&PackedAlpha, Packed + RecordLayout::Color + 12, sizeof(float));
					if (PackedAlpha < (1.0f / 255.0f))
					{
						++Dropped;
						continue;
					}

					const FVector3f Position = ReadRecordPosition(Packed);

					const uint32 QX = static_cast<uint32>(FMath::Clamp(
						(Position.X - BoundsMin.X) * InvExtent.X * ((1 << MortonBits) - 1), 0.0f, static_cast<float>((1 << MortonBits) - 1)));
					const uint32 QY = static_cast<uint32>(FMath::Clamp(
						(Position.Y - BoundsMin.Y) * InvExtent.Y * ((1 << MortonBits) - 1), 0.0f, static_cast<float>((1 << MortonBits) - 1)));
					const uint32 QZ = static_cast<uint32>(FMath::Clamp(
						(Position.Z - BoundsMin.Z) * InvExtent.Z * ((1 << MortonBits) - 1), 0.0f, static_cast<float>((1 << MortonBits) - 1)));

					const int32 Cell = static_cast<int32>(Morton3D(QX, QY, QZ) >> KeyShift);
					CellBuffers.FindOrAdd(Cell).Append(Packed, RecordLayout::BaseStride);
					BufferedBytes += RecordLayout::BaseStride;

					if (CellBuffers.FindChecked(Cell).Num() >= CellBatchBytes)
					{
						if (!FlushCell(Cell))
						{
							return false;
						}
					}

					if (BufferedBytes >= TotalBatchBytes)
					{
						for (const TPair<int32, TArray<uint8>>& Pair : CellBuffers)
						{
							if (!FlushCell(Pair.Key))
							{
								return false;
							}
						}
					}
				}

				Remaining -= Count;
			}

			for (const TPair<int32, TArray<uint8>>& Pair : CellBuffers)
			{
				if (!FlushCell(Pair.Key))
				{
					return false;
				}
			}

			if (Dropped > 0)
			{
				UE_LOG(LogGSStreamPly, Log, TEXT("%lld fully transparent vertices dropped while bucketing"), Dropped);
			}

			return true;
		}

		void FStreamPacker::SortRange(int32 Start, int32 Count)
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

		void FStreamPacker::Recurse(int32 Start, int32 Count, int32 Depth, FString& OutError)
		{
			if (Count <= Settings.TargetNodeSplats || Depth >= Settings.MaxDepth + GridDepth)
			{
				AppendNode(Start, Count, Depth, OutError);
				return;
			}

			const int32 Shift = 63 - 3 * (Depth + 1);
			if (Shift < 0)
			{
				AppendNode(Start, Count, Depth, OutError);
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
				const int32 Half = Count / 2;
				Recurse(Start, Half, Depth, OutError);
				if (!OutError.IsEmpty()) { return; }
				Recurse(Start + Half, Count - Half, Depth, OutError);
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
					Recurse(Position, BucketCounts[Bucket], Depth + 1, OutError);
					if (!OutError.IsEmpty()) { return; }
					Position += BucketCounts[Bucket];
				}
			}
		}

		bool FStreamPacker::AppendNode(int32 Start, int32 Count, int32 Depth, FString& OutError)
		{
			if (Count <= 0)
			{
				return true;
			}

			if (Entries.Num() >= ReservedNodes)
			{
				OutError = TEXT("Node table reserve was too small; rebuild with a larger TargetNodeSplats");
				return false;
			}

			FNodeEntryDisk Entry;
			FMemory::Memzero(Entry);

			FVector3f Min(TNumericLimits<float>::Max());
			FVector3f Max(-TNumericLimits<float>::Max());
			for (int32 Index = Start; Index < Start + Count; ++Index)
			{
				const FVector3f Position = ReadRecordPosition(Records.GetData() + static_cast<int64>(Order[Index]) * RecordLayout::BaseStride);
				Min = FVector3f(FMath::Min(Min.X, Position.X), FMath::Min(Min.Y, Position.Y), FMath::Min(Min.Z, Position.Z));
				Max = FVector3f(FMath::Max(Max.X, Position.X), FMath::Max(Max.Y, Position.Y), FMath::Max(Max.Z, Position.Z));
			}

			Entry.Center[0] = (Min.X + Max.X) * 0.5f;
			Entry.Center[1] = (Min.Y + Max.Y) * 0.5f;
			Entry.Center[2] = (Min.Z + Max.Z) * 0.5f;
			Entry.Radius = ((Max - Min) * 0.5f).Size();
			Entry.BoundsMin[0] = Min.X;
			Entry.BoundsMin[1] = Min.Y;
			Entry.BoundsMin[2] = Min.Z;
			Entry.BoundsMax[0] = Max.X;
			Entry.BoundsMax[1] = Max.Y;
			Entry.BoundsMax[2] = Max.Z;
			Entry.Parent = INDEX_NONE;
			Entry.FirstChild = INDEX_NONE;
			Entry.NumChildren = 0;
			Entry.Level = Depth;

			int32 LodCount = 0;
			for (int32 Lod = 0; Lod < Settings.MaxLods; ++Lod)
			{
				const int32 Stride = 1 << Lod;
				const int32 LodCountSplats = (Count + Stride - 1) / Stride;

				if (Lod > 0 && LodCountSplats < Settings.MinLodSplats)
				{
					break;
				}

				TArray<uint8> Bytes;
				Bytes.SetNumUninitialized(LodCountSplats * RecordLayout::BaseStride);
				for (int32 Index = 0; Index < LodCountSplats; ++Index)
				{
					const int32 Source = Order[Start + FMath::Min(Index * Stride, Count - 1)];
					FMemory::Memcpy(
						Bytes.GetData() + static_cast<int64>(Index) * RecordLayout::BaseStride,
						Records.GetData() + static_cast<int64>(Source) * RecordLayout::BaseStride,
						RecordLayout::BaseStride);
				}

				const int64 Offset = Output->Tell();
				if (!Output->Write(Bytes.GetData(), Bytes.Num()))
				{
					OutError = TEXT("Failed to write node payload");
					return false;
				}

				Entry.Lods[Lod].Offset = static_cast<uint64>(Offset);
				Entry.Lods[Lod].Count = static_cast<uint32>(LodCountSplats);
				++LodCount;
				TotalStored += LodCountSplats;
			}

			Entry.LodCount = LodCount;
			Entries.Add(Entry);
			return true;
		}

		bool FStreamPacker::ProcessCells(const FString& CellDir, FString& OutError)
		{
			TArray<FString> CellFiles;
			IFileManager::Get().FindFiles(CellFiles, *(CellDir / TEXT("*.bin")), /*Files*/ true, /*Directories*/ false);

			if (CellFiles.Num() == 0)
			{
				OutError = TEXT("Bucketing produced no cells");
				return false;
			}

			CellFiles.Sort();

			const double StartTime = FPlatformTime::Seconds();
			for (int32 FileIndex = 0; FileIndex < CellFiles.Num(); ++FileIndex)
			{
				const FString CellPath = FPaths::Combine(CellDir, CellFiles[FileIndex]);

				TArray<uint8> Bytes;
				if (!FFileHelper::LoadFileToArray(Bytes, *CellPath))
				{
					OutError = FString::Printf(TEXT("Unable to read cell '%s'"), *CellPath);
					return false;
				}

				if (Bytes.Num() > MaxCellBytes && CellFiles.Num() > 1)
				{
					OutError = FString::Printf(
						TEXT("Cell '%s' holds %lld MB after bucketing. The scene is too clustered for %d cells; ")
						TEXT("rebuild with a smaller TargetNodeSplats."),
						*CellFiles[FileIndex], static_cast<int64>(Bytes.Num()) / (1024 * 1024), NumCells);
					return false;
				}

				const int32 Count = Bytes.Num() / RecordLayout::BaseStride;
				Records = MoveTemp(Bytes);

				Keys.SetNumUninitialized(Count);
				for (int32 Index = 0; Index < Count; ++Index)
				{
					const FVector3f Position = ReadRecordPosition(Records.GetData() + static_cast<int64>(Index) * RecordLayout::BaseStride);
					const uint32 QX = static_cast<uint32>(FMath::Clamp(
						(Position.X - BoundsMin.X) * InvExtent.X * ((1 << MortonBits) - 1), 0.0f, static_cast<float>((1 << MortonBits) - 1)));
					const uint32 QY = static_cast<uint32>(FMath::Clamp(
						(Position.Y - BoundsMin.Y) * InvExtent.Y * ((1 << MortonBits) - 1), 0.0f, static_cast<float>((1 << MortonBits) - 1)));
					const uint32 QZ = static_cast<uint32>(FMath::Clamp(
						(Position.Z - BoundsMin.Z) * InvExtent.Z * ((1 << MortonBits) - 1), 0.0f, static_cast<float>((1 << MortonBits) - 1)));
					Keys[Index] = Morton3D(QX, QY, QZ);
				}

				Order.SetNumUninitialized(Count);
				for (int32 Index = 0; Index < Count; ++Index)
				{
					Order[Index] = Index;
				}

				SortRange(0, Count);
				Recurse(0, Count, GridDepth, OutError);
				if (!OutError.IsEmpty())
				{
					return false;
				}

				if ((FileIndex % 512) == 0)
				{
					UE_LOG(LogGSStreamPly, Log, TEXT("cells %d / %d, %d nodes, %.0fs"),
						FileIndex + 1, CellFiles.Num(), Entries.Num(), FPlatformTime::Seconds() - StartTime);
				}
			}

			return true;
		}

		bool FStreamPacker::OpenOutput(const FString& OutputPath, FString& OutError)
		{
			Output.Reset(FPlatformFileManager::Get().GetPlatformFile().OpenWrite(*OutputPath, /*bAppend*/ false, /*bAllowRead*/ true));
			if (!Output)
			{
				OutError = FString::Printf(TEXT("Unable to open '%s' for writing"), *OutputPath);
				return false;
			}

			// Reserve room for the node table up front. Every split can add at most
			// four children, so four entries per target-sized chunk is a safe bound.
			const int64 Chunks = Layout.VertexCount / FMath::Max(Settings.TargetNodeSplats, 1) + 1;
			const int32 MaxNodes = static_cast<int32>(FMath::Min<int64>(Chunks * 4 + 1024, MAX_int32 / NodeEntrySize));
			ReservedNodes = MaxNodes;

			FHeaderDisk Header;
			FMemory::Memzero(Header);
			Header.Magic = PackMagic;
			Header.Version = PackVersion;
			Header.NumNodes = 0;
			Header.MaxLevel = 0;
			Header.NodeTableOffset = HeaderSize;
			Header.TotalSplats = static_cast<uint64>(Layout.VertexCount);
			Header.Flags = 0;
			Header.Stride = RecordLayout::BaseStride;
			Header.BoundsMin[0] = BoundsMin.X;
			Header.BoundsMin[1] = BoundsMin.Y;
			Header.BoundsMin[2] = BoundsMin.Z;
			Header.BoundsMax[0] = BoundsMax.X;
			Header.BoundsMax[1] = BoundsMax.Y;
			Header.BoundsMax[2] = BoundsMax.Z;

			TArray<uint8> ZeroTable;
			ZeroTable.SetNumZeroed(MaxNodes * NodeEntrySize);

			if (!Output->Write(reinterpret_cast<const uint8*>(&Header), sizeof(Header))
				|| !Output->Write(ZeroTable.GetData(), ZeroTable.Num()))
			{
				OutError = TEXT("Failed to reserve the node table");
				return false;
			}

			Entries.Reserve(FMath::Min(MaxNodes, 1 << 20));
			return true;
		}

		bool FStreamPacker::Run(const FString& PlyPath, const FString& OutputPath, const FBuildSettings& InSettings,
			const FStreamTransform& InTransform, FBuildStats& OutStats, FString& OutError)
		{
			const double StartTime = FPlatformTime::Seconds();
			Settings = InSettings;
			Settings.TargetNodeSplats = FMath::Max(Settings.TargetNodeSplats, 1024);
			Settings.MaxLods = FMath::Clamp(Settings.MaxLods, 1, MaxLods);
			Settings.MaxDepth = FMath::Clamp(Settings.MaxDepth, 1, 12);
			Transform = InTransform;

			if (!ParsePlyLayout(PlyPath, Layout, OutError) || !MakeDecoder(Layout, Decoder, OutError))
			{
				return false;
			}

			UE_LOG(LogGSStreamPly, Log, TEXT("PLY: %lld vertices, %d bytes per vertex, %d properties"),
				Layout.VertexCount, Layout.Stride, Layout.Properties.Num());

			if (!ComputeBounds(PlyPath, OutError))
			{
				return false;
			}

			GridDepth = 0;
			while (GridDepth < 6)
			{
				const int64 Cells = static_cast<int64>(1) << (3 * (GridDepth + 1));
				if (Cells * Settings.TargetNodeSplats > Layout.VertexCount * 2)
				{
					break;
				}
				++GridDepth;
			}
			NumCells = 1 << (3 * GridDepth);

			const FString CellDir = FPaths::Combine(
				FPaths::GetPath(OutputPath),
				FPaths::GetBaseFilename(OutputPath) + TEXT(".cells"));

			IFileManager::Get().DeleteDirectory(*CellDir, /*RequireExists*/ false, /*Tree*/ true);

			if (!OpenOutput(OutputPath, OutError))
			{
				return false;
			}

			const double BucketStart = FPlatformTime::Seconds();
			if (!BucketCells(PlyPath, CellDir, OutError))
			{
				Output.Reset();
				IFileManager::Get().DeleteDirectory(*CellDir, false, true);
				return false;
			}
			UE_LOG(LogGSStreamPly, Log, TEXT("Bucketed into %d cells in %.1fs"), NumCells, FPlatformTime::Seconds() - BucketStart);

			const double CellStart = FPlatformTime::Seconds();
			const bool bProcessed = ProcessCells(CellDir, OutError);
			UE_LOG(LogGSStreamPly, Log, TEXT("Processed cells in %.1fs, %d nodes"), FPlatformTime::Seconds() - CellStart, Entries.Num());

			IFileManager::Get().DeleteDirectory(*CellDir, false, true);

			if (!bProcessed)
			{
				Output.Reset();
				return false;
			}

			// Patch the table and header now that the node count is known.
			FHeaderDisk Header;
			FMemory::Memzero(Header);
			Header.Magic = PackMagic;
			Header.Version = PackVersion;
			Header.NumNodes = static_cast<uint32>(Entries.Num());
			Header.MaxLevel = 0;
			Header.NodeTableOffset = HeaderSize;
			Header.TotalSplats = static_cast<uint64>(Layout.VertexCount);
			Header.Flags = 0;
			Header.Stride = RecordLayout::BaseStride;
			Header.BoundsMin[0] = BoundsMin.X;
			Header.BoundsMin[1] = BoundsMin.Y;
			Header.BoundsMin[2] = BoundsMin.Z;
			Header.BoundsMax[0] = BoundsMax.X;
			Header.BoundsMax[1] = BoundsMax.Y;
			Header.BoundsMax[2] = BoundsMax.Z;

			for (const FNodeEntryDisk& Entry : Entries)
			{
				Header.MaxLevel = FMath::Max(Header.MaxLevel, static_cast<uint32>(Entry.Level));
			}

			if (!Output->Seek(HeaderSize)
				|| !Output->Write(reinterpret_cast<const uint8*>(Entries.GetData()), static_cast<int64>(Entries.Num()) * NodeEntrySize)
				|| !Output->Seek(0)
				|| !Output->Write(reinterpret_cast<const uint8*>(&Header), sizeof(Header)))
			{
				OutError = TEXT("Failed to patch the pack header and node table");
				return false;
			}

			Output->Flush(true);
			const int64 FileBytes = Output->Size();
			Output.Reset();

			OutStats.NodeCount = Entries.Num();
			OutStats.SourceSplats = Layout.VertexCount;
			OutStats.KeptSplats = Layout.VertexCount;
			OutStats.StoredSplats = TotalStored;
			OutStats.FileBytes = FileBytes;
			OutStats.Seconds = FPlatformTime::Seconds() - StartTime;

			UE_LOG(LogGSStreamPly, Log,
				TEXT("Wrote %s: %d nodes, %lld splats stored, %.1f MB, %.1fs"),
				*OutputPath, OutStats.NodeCount, OutStats.StoredSplats,
				static_cast<double>(FileBytes) / (1024.0 * 1024.0), OutStats.Seconds);

			return true;
		}
	}

	bool BuildPackFromPly(
		const FString& PlyPath,
		const FString& OutputPath,
		const FBuildSettings& Settings,
		const FStreamTransform& Transform,
		FBuildStats& OutStats,
		FString& OutError)
	{
		FStreamPacker Packer;
		return Packer.Run(PlyPath, OutputPath, Settings, Transform, OutStats, OutError);
	}
}
