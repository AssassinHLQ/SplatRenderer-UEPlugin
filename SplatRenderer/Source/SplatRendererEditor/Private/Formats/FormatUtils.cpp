// Copyright (c) 2026 Splat Renderer contributors.
// SPDX-License-Identifier: MIT

#include "Formats/FormatUtils.h"

#if WITH_EDITOR

#include "Dom/JsonObject.h"
#include "Math/Float16.h"
#include "Misc/FileHelper.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

#include "zlib.h"

DEFINE_LOG_CATEGORY_STATIC(LogSplatFormats, Log, All);

namespace SplatFormats
{
	float HalfToFloat(uint16 Half)
	{
		FFloat16 Value;
		Value.Encoded = Half;
		return Value.GetFloat();
	}

	namespace
	{
		/**
		 * Runs zlib inflate over Src, growing Out as needed.
		 * WindowBits: 15 + 16 for gzip, -15 for raw deflate.
		 */
		bool InflateWithWindowBits(const uint8* Src, int64 SrcSize, int WindowBits, TArray<uint8>& Out, FString& OutError)
		{
			if (SrcSize > MAX_uint32)
			{
				OutError = TEXT("zlib: compressed payload exceeds 4 GB");
				return false;
			}

			z_stream Stream = {};
			if (inflateInit2(&Stream, WindowBits) != Z_OK)
			{
				OutError = TEXT("zlib: inflateInit2 failed");
				return false;
			}

			// Compressed splat payloads expand by 2-4x; start there and grow.
			const int64 Capacity = FMath::Max<int64>(SrcSize * 3, 1 << 16);
			Out.SetNumUninitialized(static_cast<int32>(Capacity));

			Stream.next_in = const_cast<Bytef*>(Src);
			Stream.avail_in = static_cast<uInt>(SrcSize);
			Stream.next_out = Out.GetData();
			Stream.avail_out = static_cast<uInt>(Out.Num());

			int64 Written = 0;
			int32 Result = Z_OK;
			while (true)
			{
				if (Stream.avail_out == 0)
				{
					const int32 Previous = Out.Num();
					const int64 Next = FMath::Min<int64>(static_cast<int64>(Previous) * 2, MAX_int32 - 1);
					if (Next <= Previous)
					{
						OutError = TEXT("zlib: decompressed payload is too large");
						inflateEnd(&Stream);
						return false;
					}

					Out.SetNumUninitialized(static_cast<int32>(Next), EAllowShrinking::No);
					Stream.next_out = Out.GetData() + Written;
					Stream.avail_out = static_cast<uInt>(Out.Num() - Written);
				}

				const uInt Available = Stream.avail_out;
				Result = inflate(&Stream, Z_NO_FLUSH);
				Written += static_cast<int64>(Available - Stream.avail_out);

				if (Result == Z_STREAM_END)
				{
					break;
				}

				if (Result == Z_OK)
				{
					continue;
				}

				inflateEnd(&Stream);
				OutError = FString::Printf(TEXT("zlib: inflate failed (%d)"), Result);
				return false;
			}

			inflateEnd(&Stream);

			Out.SetNum(static_cast<int32>(Written), EAllowShrinking::No);
			return true;
		}
	}

	bool GunzipBuffer(const uint8* Src, int64 SrcSize, TArray<uint8>& Out, FString& OutError)
	{
		if (!Src || SrcSize <= 0)
		{
			OutError = TEXT("Empty gzip payload");
			return false;
		}

		return InflateWithWindowBits(Src, SrcSize, 15 + 16, Out, OutError);
	}

	bool GunzipPrefix(const uint8* Src, int64 SrcSize, int64 MaxBytes, TArray<uint8>& Out, FString& OutError)
	{
		if (!Src || SrcSize <= 0 || MaxBytes <= 0)
		{
			OutError = TEXT("Empty gzip payload");
			return false;
		}

		z_stream Stream = {};
		if (inflateInit2(&Stream, 15 + 16) != Z_OK)
		{
			OutError = TEXT("zlib: inflateInit2 failed");
			return false;
		}

		Out.SetNumUninitialized(static_cast<int32>(MaxBytes));
		Stream.next_in = const_cast<Bytef*>(Src);
		Stream.avail_in = static_cast<uInt>(FMath::Min<int64>(SrcSize, MAX_uint32));
		Stream.next_out = Out.GetData();
		Stream.avail_out = static_cast<uInt>(MaxBytes);

		int32 Result = inflate(&Stream, Z_NO_FLUSH);
		const int64 Written = MaxBytes - Stream.avail_out;

		inflateEnd(&Stream);

		if (Result != Z_OK && Result != Z_STREAM_END)
		{
			OutError = FString::Printf(TEXT("zlib: inflate failed (%d)"), Result);
			return false;
		}

		if (Written <= 0)
		{
			OutError = TEXT("gzip stream produced no data");
			return false;
		}

		Out.SetNum(static_cast<int32>(Written), EAllowShrinking::No);
		return true;
	}

	bool InflateRaw(const uint8* Src, int64 SrcSize, int64 UncompressedSize, TArray<uint8>& Out, FString& OutError)
	{
		if (!Src || SrcSize <= 0 || UncompressedSize <= 0)
		{
			OutError = TEXT("Empty deflate payload");
			return false;
		}

		Out.SetNumUninitialized(static_cast<int32>(UncompressedSize));

		z_stream Stream = {};
		if (inflateInit2(&Stream, -15) != Z_OK)
		{
			OutError = TEXT("zlib: inflateInit2 failed");
			return false;
		}

		Stream.next_in = const_cast<Bytef*>(Src);
		Stream.avail_in = static_cast<uInt>(SrcSize);
		Stream.next_out = Out.GetData();
		Stream.avail_out = static_cast<uInt>(UncompressedSize);

		const int32 Result = inflate(&Stream, Z_FINISH);
		inflateEnd(&Stream);

		if (Result != Z_STREAM_END)
		{
			OutError = FString::Printf(TEXT("zlib: raw inflate failed (%d)"), Result);
			return false;
		}

		return true;
	}

	bool LoadFileBytes(const FString& Path, TArray<uint8>& Out, FString& OutError)
	{
		if (!FFileHelper::LoadFileToArray(Out, *Path))
		{
			OutError = FString::Printf(TEXT("Unable to read '%s'"), *Path);
			return false;
		}

		return true;
	}

	bool LoadJsonFile(const FString& Path, TSharedPtr<FJsonObject>& OutObject, FString& OutError)
	{
		FString Text;
		if (!FFileHelper::LoadFileToString(Text, *Path))
		{
			OutError = FString::Printf(TEXT("Unable to read '%s'"), *Path);
			return false;
		}

		// Tolerate a UTF-8 BOM, which some exporters write.
		Text.RemoveFromStart(TEXT("\xFEFF"));

		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Text);
		if (!FJsonSerializer::Deserialize(Reader, OutObject) || !OutObject.IsValid())
		{
			OutError = FString::Printf(TEXT("'%s' is not valid JSON"), *Path);
			return false;
		}

		return true;
	}
}

#endif // WITH_EDITOR
