// Copyright (c) 2026 Splat Renderer contributors.
// SPDX-License-Identifier: MIT

#include "Formats/SplatReaders.h"

#if WITH_EDITOR

#include "Formats/FormatUtils.h"

#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

DEFINE_LOG_CATEGORY_STATIC(LogSplatSsproj, Log, All);

namespace SplatFormats
{
	namespace
	{
		constexpr uint32 ZipLocalHeaderSignature = 0x04034b50;
		constexpr uint32 ZipCentralHeaderSignature = 0x02014b50;
		constexpr uint32 ZipEndOfCentralDirectorySignature = 0x06054b50;
		constexpr uint16 ZipMethodStored = 0;
		constexpr uint16 ZipMethodDeflate = 8;

		struct FZipEntry
		{
			FString Name;
			uint16 Method = 0;
			uint32 CompressedSize = 0;
			uint32 UncompressedSize = 0;
			uint32 LocalHeaderOffset = 0;
		};

		bool ParseCentralDirectory(const FByteReader& Reader, TArray<FZipEntry>& OutEntries, FString& OutError)
		{
			// End of central directory sits in the last 64 KB (comment length is 16 bit).
			const int64 Size = Reader.GetSize();
			const int64 SearchStart = FMath::Max<int64>(0, Size - 65557);

			int64 EndOffset = INDEX_NONE;
			for (int64 Offset = Size - 22; Offset >= SearchStart; --Offset)
			{
				if (Reader.ReadU32(Offset) == ZipEndOfCentralDirectorySignature)
				{
					EndOffset = Offset;
					break;
				}
			}

			if (EndOffset == INDEX_NONE)
			{
				OutError = TEXT("Not a zip archive (no end of central directory record).");
				return false;
			}

			const int32 EntryCount = Reader.ReadU16(EndOffset + 10);
			const uint32 CentralOffset = Reader.ReadU32(EndOffset + 16);

			int64 Offset = CentralOffset;
			for (int32 Index = 0; Index < EntryCount; ++Index)
			{
				if (Reader.ReadU32(Offset) != ZipCentralHeaderSignature)
				{
					OutError = TEXT("Corrupt zip central directory.");
					return false;
				}

				FZipEntry Entry;
				Entry.Method = Reader.ReadU16(Offset + 10);
				Entry.CompressedSize = Reader.ReadU32(Offset + 20);
				Entry.UncompressedSize = Reader.ReadU32(Offset + 24);
				const int32 NameLength = Reader.ReadU16(Offset + 28);
				const int32 ExtraLength = Reader.ReadU16(Offset + 30);
				const int32 CommentLength = Reader.ReadU16(Offset + 32);
				Entry.LocalHeaderOffset = Reader.ReadU32(Offset + 42);

				if (!Reader.IsInRange(Offset + 46, NameLength))
				{
					OutError = TEXT("Corrupt zip entry name.");
					return false;
				}

				const uint8* NameBytes = Reader.GetData() + Offset + 46;
				const FUTF8ToTCHAR Converted(reinterpret_cast<const ANSICHAR*>(NameBytes), NameLength);
				Entry.Name = FString(Converted.Length(), Converted.Get());

				OutEntries.Add(MoveTemp(Entry));
				Offset += 46 + NameLength + ExtraLength + CommentLength;
			}

			return true;
		}

		bool ExtractEntry(const FByteReader& Reader, const FZipEntry& Entry, TArray<uint8>& Out, FString& OutError)
		{
			int64 Offset = Entry.LocalHeaderOffset;
			if (Reader.ReadU32(Offset) != ZipLocalHeaderSignature)
			{
				OutError = FString::Printf(TEXT("Zip entry '%s' has a corrupt local header."), *Entry.Name);
				return false;
			}

			const int32 NameLength = Reader.ReadU16(Offset + 26);
			const int32 ExtraLength = Reader.ReadU16(Offset + 28);
			const int64 DataOffset = Offset + 30 + NameLength + ExtraLength;

			if (!Reader.IsInRange(DataOffset, Entry.CompressedSize))
			{
				OutError = FString::Printf(TEXT("Zip entry '%s' runs past the end of the archive."), *Entry.Name);
				return false;
			}

			const uint8* Source = Reader.GetData() + DataOffset;

			if (Entry.Method == ZipMethodStored)
			{
				Out.SetNumUninitialized(static_cast<int32>(Entry.CompressedSize));
				FMemory::Memcpy(Out.GetData(), Source, Entry.CompressedSize);
				return true;
			}

			if (Entry.Method == ZipMethodDeflate)
			{
				return InflateRaw(Source, Entry.CompressedSize, Entry.UncompressedSize, Out, OutError);
			}

			OutError = FString::Printf(TEXT("Zip entry '%s' uses unsupported compression method %u."), *Entry.Name, Entry.Method);
			return false;
		}

		FString ReadDocumentResourceName(const TArray<uint8>& DocumentBytes, int32 ResourceIndex, int32& OutResourceCount, FString& OutError)
		{
			FString Text;
			FFileHelper::BufferToString(Text, DocumentBytes.GetData(), DocumentBytes.Num());
			Text.RemoveFromStart(TEXT("\xFEFF"));

			TSharedPtr<FJsonObject> Root;
			const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Text);
			if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid())
			{
				OutError = TEXT("document.json is not valid JSON.");
				return FString();
			}

			const TArray<TSharedPtr<FJsonValue>>* Resources = nullptr;
			if (!Root->TryGetArrayField(TEXT("resources"), Resources) || !Resources)
			{
				OutResourceCount = 0;
				return FString();
			}

			OutResourceCount = Resources->Num();
			if (ResourceIndex < 0 || ResourceIndex >= Resources->Num())
			{
				return FString();
			}

			const TSharedPtr<FJsonObject> Resource = (*Resources)[ResourceIndex]->AsObject();
			if (!Resource.IsValid())
			{
				return FString();
			}

			FString Filename;
			if (!Resource->TryGetStringField(TEXT("filename"), Filename))
			{
				Resource->TryGetStringField(TEXT("name"), Filename);
			}

			return Filename;
		}
	}

	bool PeekSsproj(const FString& Path, int32& OutResourceCount, FString& OutError)
	{
		OutResourceCount = 0;

		TArray<uint8> Bytes;
		if (!LoadFileBytes(Path, Bytes, OutError))
		{
			return false;
		}

		const FByteReader Reader(Bytes.GetData(), Bytes.Num());

		TArray<FZipEntry> Entries;
		if (!ParseCentralDirectory(Reader, Entries, OutError))
		{
			return false;
		}

		const FZipEntry* DocumentEntry = Entries.FindByPredicate([](const FZipEntry& Entry)
		{
			return Entry.Name.EndsWith(TEXT("document.json"), ESearchCase::IgnoreCase);
		});

		if (!DocumentEntry)
		{
			OutError = TEXT("Project archive has no document.json.");
			return false;
		}

		TArray<uint8> DocumentBytes;
		if (!ExtractEntry(Reader, *DocumentEntry, DocumentBytes, OutError))
		{
			return false;
		}

		int32 ResourceCount = 0;
		ReadDocumentResourceName(DocumentBytes, 0, ResourceCount, OutError);
		if (!OutError.IsEmpty())
		{
			return false;
		}

		OutResourceCount = FMath::Max(ResourceCount, 1);
		return true;
	}

	bool ExtractSsprojResource(
		const FString& Path,
		int32 ResourceIndex,
		FString& OutPlyPath,
		int32& OutResourceCount,
		FString& OutError)
	{
		OutResourceCount = 0;

		TArray<uint8> Bytes;
		if (!LoadFileBytes(Path, Bytes, OutError))
		{
			return false;
		}

		const FByteReader Reader(Bytes.GetData(), Bytes.Num());

		TArray<FZipEntry> Entries;
		if (!ParseCentralDirectory(Reader, Entries, OutError))
		{
			return false;
		}

		const FZipEntry* DocumentEntry = Entries.FindByPredicate([](const FZipEntry& Entry)
		{
			return Entry.Name.EndsWith(TEXT("document.json"), ESearchCase::IgnoreCase);
		});

		if (!DocumentEntry)
		{
			OutError = TEXT("Project archive has no document.json.");
			return false;
		}

		TArray<uint8> DocumentBytes;
		if (!ExtractEntry(Reader, *DocumentEntry, DocumentBytes, OutError))
		{
			return false;
		}

		OutError.Reset();
		FString ResourceName = ReadDocumentResourceName(DocumentBytes, ResourceIndex, OutResourceCount, OutError);
		if (!OutError.IsEmpty())
		{
			return false;
		}

		// Prefer the manifest, but fall back to any PLY in the archive so a
		// hand-edited project still opens.
		const FZipEntry* PlyEntry = nullptr;
		if (!ResourceName.IsEmpty())
		{
			PlyEntry = Entries.FindByPredicate([&ResourceName](const FZipEntry& Entry)
			{
				return Entry.Name.Equals(ResourceName, ESearchCase::IgnoreCase)
					|| Entry.Name.EndsWith(TEXT("/") + ResourceName, ESearchCase::IgnoreCase);
			});
		}

		if (!PlyEntry)
		{
			PlyEntry = Entries.FindByPredicate([](const FZipEntry& Entry)
			{
				return Entry.Name.EndsWith(TEXT(".ply"), ESearchCase::IgnoreCase);
			});
		}

		if (!PlyEntry)
		{
			OutError = TEXT("Project archive contains no splat resource (.ply).");
			return false;
		}

		TArray<uint8> PlyBytes;
		if (!ExtractEntry(Reader, *PlyEntry, PlyBytes, OutError))
		{
			return false;
		}

		const FString TempDirectory = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("SplatRenderer"), TEXT("Import"));
		IFileManager::Get().MakeDirectory(*TempDirectory, /*Tree*/ true);

		OutPlyPath = FPaths::CreateTempFilename(*TempDirectory, TEXT("ssproj_"), TEXT(".ply"));
		if (OutPlyPath.IsEmpty() || !FFileHelper::SaveArrayToFile(PlyBytes, *OutPlyPath))
		{
			OutError = TEXT("Unable to write the extracted splat resource to disk.");
			return false;
		}

		if (OutResourceCount <= 0)
		{
			OutResourceCount = 1;
		}

		UE_LOG(LogSplatSsproj, Log, TEXT("Extracted '%s' (%d bytes) from '%s'"),
			*PlyEntry->Name, PlyBytes.Num(), *Path);

		return true;
	}
}

#endif // WITH_EDITOR
