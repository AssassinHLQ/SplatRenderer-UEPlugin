// Copyright (c) 2026 Splat Renderer contributors.
// SPDX-License-Identifier: MIT

#include "SogReader.h"

#if WITH_EDITOR

#include "WebPLite.h"

#if __has_include("FileUtilities/ZipArchiveReader.h")
#include "FileUtilities/ZipArchiveReader.h"
#else
#include "Misc/ZipArchiveReader.h"
#endif
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformFileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

DEFINE_LOG_CATEGORY_STATIC(LogSplatRendererSog, Log, All);

namespace
{
	constexpr float kSH_C0 = 0.28209479177387814f;
	// 16 bit position quantisation, matching the SOG specification.
	constexpr double kPositionLevels = 65535.0;

	/** Undo the symmetric log transform used for positions: sign(n) * (exp(|n|) - 1). */
	FORCEINLINE float UnlogPosition(double InValue)
	{
		const double Magnitude = FMath::Abs(InValue);
		const double Result = FMath::Exp(Magnitude) - 1.0;
		return static_cast<float>(InValue < 0.0 ? -Result : Result);
	}

	FORCEINLINE float DecodePositionChannel(uint8 Low, uint8 High, float Min, float Max)
	{
		const uint32 Quantised = (static_cast<uint32>(High) << 8) | static_cast<uint32>(Low);
		const double Alpha = static_cast<double>(Quantised) / kPositionLevels;
		const double LogValue = static_cast<double>(Min) + Alpha * (static_cast<double>(Max) - static_cast<double>(Min));
		return UnlogPosition(LogValue);
	}

	/** Reads a JSON number array of the given length. */
	bool ReadFloatArray(const TSharedPtr<FJsonValue>& Value, int32 ExpectedNum, TArray<float>& OutValues)
	{
		if (!Value.IsValid() || Value->Type != EJson::Array)
		{
			return false;
		}
		const TArray<TSharedPtr<FJsonValue>>& Array = Value->AsArray();
		if (ExpectedNum > 0 && Array.Num() != ExpectedNum)
		{
			return false;
		}
		OutValues.Reset(Array.Num());
		for (const TSharedPtr<FJsonValue>& Entry : Array)
		{
			OutValues.Add(static_cast<float>(Entry->AsNumber()));
		}
		return true;
	}

	/**
	 * Uniform abstraction over the two SOG layouts: a single .sog zip with
	 * stored entries, or a directory next to a meta.json.
	 */
	class FSogSource
	{
	public:
		explicit FSogSource(const FString& InPath)
			: Path(InPath)
		{
			if (IFileManager::Get().DirectoryExists(*InPath))
			{
				bIsDirectory = true;
			}
			else
			{
				TUniquePtr<IFileHandle> Handle(FPlatformFileManager::Get().GetPlatformFile().OpenRead(*InPath));
				if (Handle)
				{
					ZipReader = MakeUnique<FZipArchiveReader>(Handle.Release());
				}
			}
		}

		bool IsValid() const
		{
			return bIsDirectory || (ZipReader.IsValid() && ZipReader->IsValid());
		}

		bool Read(const FString& EntryName, TArray<uint8>& OutData) const
		{
			if (bIsDirectory)
			{
				const FString FullPath = FPaths::Combine(Path, EntryName);
				return FFileHelper::LoadFileToArray(OutData, *FullPath);
			}
			if (!ZipReader.IsValid())
			{
				return false;
			}
			return ZipReader->TryReadFile(EntryName, OutData);
		}

	private:
		FString Path;
		bool bIsDirectory = false;
		TUniquePtr<FZipArchiveReader> ZipReader;
	};

	bool DecodeImage(const FSogSource& Source, const FString& FileName, WebPLite::FImage& OutImage, FString& OutError)
	{
		TArray<uint8> Bytes;
		if (!Source.Read(FileName, Bytes))
		{
			OutError = FString::Printf(TEXT("missing SOG entry '%s'"), *FileName);
			return false;
		}

		std::string Error;
		if (!WebPLite::Decode(Bytes.GetData(), static_cast<size_t>(Bytes.Num()), OutImage, &Error))
		{
			OutError = FString::Printf(TEXT("failed to decode '%s': %s"), *FileName, UTF8_TO_TCHAR(Error.c_str()));
			return false;
		}

		if (OutImage.Width <= 0 || OutImage.Height <= 0)
		{
			OutError = FString::Printf(TEXT("'%s' decoded to an empty image"), *FileName);
			return false;
		}
		return true;
	}

	/** Reads the "files" array of a property block. */
	bool ReadFiles(const TSharedPtr<FJsonObject>& Block, TArray<FString>& OutFiles)
	{
		if (!Block.IsValid())
		{
			return false;
		}
		const TArray<TSharedPtr<FJsonValue>>* Files = nullptr;
		if (!Block->TryGetArrayField(TEXT("files"), Files) || !Files)
		{
			return false;
		}
		OutFiles.Reset();
		for (const TSharedPtr<FJsonValue>& Entry : *Files)
		{
			OutFiles.Add(Entry->AsString());
		}
		return OutFiles.Num() > 0;
	}

	bool ReadCodebook(const TSharedPtr<FJsonObject>& Block, TArray<float>& OutCodebook)
	{
		if (!Block.IsValid())
		{
			return false;
		}
		return ReadFloatArray(Block->TryGetField(TEXT("codebook")), 256, OutCodebook);
	}
}

bool SplatRendererSog::IsSogPath(const FString& InPath)
{
	if (IFileManager::Get().DirectoryExists(*InPath))
	{
		return FPaths::FileExists(FPaths::Combine(InPath, TEXT("meta.json")));
	}
	return FPaths::GetExtension(InPath).Equals(TEXT("sog"), ESearchCase::IgnoreCase);
}

bool SplatRendererSog::ReadMeta(const FString& InPath, FSogMeta& OutMeta, FString& OutError)
{
	OutMeta = FSogMeta();

	if (!IsSogPath(InPath))
	{
		OutError = FString::Printf(TEXT("'%s' is not a SOG bundle"), *InPath);
		return false;
	}

	FSogSource Source(InPath);
	if (!Source.IsValid())
	{
		OutError = FString::Printf(TEXT("could not open '%s' (zip archives must use stored entries)"), *InPath);
		return false;
	}

	TArray<uint8> MetaBytes;
	if (!Source.Read(TEXT("meta.json"), MetaBytes))
	{
		OutError = TEXT("SOG bundle has no meta.json at its root");
		return false;
	}

	// meta.json is UTF-8 (with optional BOM).
	FString MetaString;
	FFileHelper::BufferToString(MetaString, MetaBytes.GetData(), MetaBytes.Num());
	MetaString.TrimStartAndEndInline();
	if (MetaString.StartsWith(TEXT("\xFEFF")))
	{
		MetaString.RightChopInline(1);
	}

	TSharedPtr<FJsonObject> Root;
	const TSharedRef<TJsonReader<TCHAR>> Reader = TJsonReaderFactory<TCHAR>::Create(MetaString);
	if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid())
	{
		OutError = TEXT("meta.json could not be parsed");
		return false;
	}

	Root->TryGetNumberField(TEXT("version"), OutMeta.Version);
	if (OutMeta.Version < 2)
	{
		OutError = FString::Printf(TEXT("unsupported SOG version %d (expected 2 or 3)"), OutMeta.Version);
		return false;
	}

	int32 CountAsInt = 0;
	if (!Root->TryGetNumberField(TEXT("count"), CountAsInt) || CountAsInt <= 0)
	{
		OutError = TEXT("meta.json has no valid 'count'");
		return false;
	}
	OutMeta.Count = CountAsInt;

	const TSharedPtr<FJsonObject>* AssetObject = nullptr;
	if (Root->TryGetObjectField(TEXT("asset"), AssetObject) && AssetObject)
	{
		(*AssetObject)->TryGetStringField(TEXT("generator"), OutMeta.Generator);
	}

	const TSharedPtr<FJsonObject>* Means = nullptr;
	if (!Root->TryGetObjectField(TEXT("means"), Means) || !Means)
	{
		OutError = TEXT("meta.json has no 'means' block");
		return false;
	}
	TArray<float> Mins, Maxs;
	if (!ReadFloatArray((*Means)->TryGetField(TEXT("mins")), 3, Mins) ||
		!ReadFloatArray((*Means)->TryGetField(TEXT("maxs")), 3, Maxs))
	{
		OutError = TEXT("meta.json 'means' block is missing mins/maxs");
		return false;
	}
	OutMeta.MeansMin = FVector3f(Mins[0], Mins[1], Mins[2]);
	OutMeta.MeansMax = FVector3f(Maxs[0], Maxs[1], Maxs[2]);

	const TSharedPtr<FJsonObject>* Scales = nullptr;
	if (!Root->TryGetObjectField(TEXT("scales"), Scales) || !ReadCodebook(*Scales, OutMeta.ScaleCodebook))
	{
		OutError = TEXT("meta.json 'scales' block has no 256 entry codebook");
		return false;
	}

	const TSharedPtr<FJsonObject>* Sh0 = nullptr;
	if (!Root->TryGetObjectField(TEXT("sh0"), Sh0) || !ReadCodebook(*Sh0, OutMeta.Sh0Codebook))
	{
		OutError = TEXT("meta.json 'sh0' block has no 256 entry codebook");
		return false;
	}

	const TSharedPtr<FJsonObject>* ShN = nullptr;
	if (Root->TryGetObjectField(TEXT("shN"), ShN) && ShN)
	{
		int32 Bands = 0;
		(*ShN)->TryGetNumberField(TEXT("bands"), Bands);
		OutMeta.SHBands = Bands;
	}

	if (!OutMeta.IsValid())
	{
		OutError = TEXT("meta.json is missing required fields");
		return false;
	}

	UE_LOG(LogSplatRendererSog, Log, TEXT("SOG v%d, %lld splats, %d SH bands, generator '%s'"),
		OutMeta.Version, OutMeta.Count, OutMeta.SHBands, *OutMeta.Generator);
	return true;
}

bool SplatRendererSog::ReadSplats(const FString& InPath, const FSogMeta& InMeta, FSogSplatArrays& OutSplats, FString& OutError)
{
	OutSplats.Reset();

	if (!InMeta.IsValid())
	{
		OutError = TEXT("invalid SOG metadata");
		return false;
	}

	FSogSource Source(InPath);
	if (!Source.IsValid())
	{
		OutError = FString::Printf(TEXT("could not open '%s'"), *InPath);
		return false;
	}

	// Resolve file names from meta.json instead of assuming defaults.
	TArray<uint8> MetaBytes;
	FString MeansLowFile = TEXT("means_l.webp");
	FString MeansHighFile = TEXT("means_u.webp");
	FString ScalesFile = TEXT("scales.webp");
	FString QuatsFile = TEXT("quats.webp");
	FString Sh0File = TEXT("sh0.webp");

	if (Source.Read(TEXT("meta.json"), MetaBytes))
	{
		FString MetaString;
		FFileHelper::BufferToString(MetaString, MetaBytes.GetData(), MetaBytes.Num());
		TSharedPtr<FJsonObject> Root;
		const TSharedRef<TJsonReader<TCHAR>> Reader = TJsonReaderFactory<TCHAR>::Create(MetaString);
		if (FJsonSerializer::Deserialize(Reader, Root) && Root.IsValid())
		{
			TArray<FString> Files;
			const TSharedPtr<FJsonObject>* Block = nullptr;

			if (Root->TryGetObjectField(TEXT("means"), Block) && ReadFiles(*Block, Files) && Files.Num() == 2)
			{
				MeansLowFile = Files[0];
				MeansHighFile = Files[1];
			}
			if (Root->TryGetObjectField(TEXT("scales"), Block) && ReadFiles(*Block, Files) && Files.Num() == 1)
			{
				ScalesFile = Files[0];
			}
			if (Root->TryGetObjectField(TEXT("quats"), Block) && ReadFiles(*Block, Files) && Files.Num() == 1)
			{
				QuatsFile = Files[0];
			}
			if (Root->TryGetObjectField(TEXT("sh0"), Block) && ReadFiles(*Block, Files) && Files.Num() == 1)
			{
				Sh0File = Files[0];
			}
		}
	}

	const int64 Count = InMeta.Count;
	const int32 NumSplats = static_cast<int32>(Count);

	OutSplats.Positions.SetNumUninitialized(NumSplats);
	OutSplats.Scales.SetNumUninitialized(NumSplats);
	OutSplats.Orientations.SetNumUninitialized(NumSplats);
	OutSplats.ColorsAndOpacities.SetNumUninitialized(NumSplats);

	// --- positions -------------------------------------------------------
	{
		WebPLite::FImage Low, High;
		if (!DecodeImage(Source, MeansLowFile, Low, OutError) || !DecodeImage(Source, MeansHighFile, High, OutError))
		{
			return false;
		}
		if (Low.Width != High.Width || Low.Height != High.Height)
		{
			OutError = TEXT("means_l and means_u have different dimensions");
			return false;
		}
		if (static_cast<int64>(Low.Width) * Low.Height < Count)
		{
			OutError = FString::Printf(TEXT("position images hold %lld pixels but meta.json declares %lld splats"),
				static_cast<int64>(Low.Width) * Low.Height, Count);
			return false;
		}

		const uint32* LowPixels = Low.Pixels.data();
		const uint32* HighPixels = High.Pixels.data();
		ParallelFor(NumSplats, [&](int32 Index)
		{
			const uint32 LowPixel = LowPixels[Index];
			const uint32 HighPixel = HighPixels[Index];
			// Internal layout is 0xAARRGGBB, so r/g/b are bytes 2/1/0.
			const float X = DecodePositionChannel(static_cast<uint8>(LowPixel & 0xff), static_cast<uint8>(HighPixel & 0xff), InMeta.MeansMin.X, InMeta.MeansMax.X);
			const float Y = DecodePositionChannel(static_cast<uint8>((LowPixel >> 8) & 0xff), static_cast<uint8>((HighPixel >> 8) & 0xff), InMeta.MeansMin.Y, InMeta.MeansMax.Y);
			const float Z = DecodePositionChannel(static_cast<uint8>((LowPixel >> 16) & 0xff), static_cast<uint8>((HighPixel >> 16) & 0xff), InMeta.MeansMin.Z, InMeta.MeansMax.Z);
			OutSplats.Positions[Index] = FVector3f(X, Y, Z);
		});
	}

	// --- scales ----------------------------------------------------------
	{
		WebPLite::FImage Image;
		if (!DecodeImage(Source, ScalesFile, Image, OutError))
		{
			return false;
		}
		if (static_cast<int64>(Image.Width) * Image.Height < Count)
		{
			OutError = TEXT("scale image is smaller than the declared splat count");
			return false;
		}

		const uint32* Pixels = Image.Pixels.data();
		const TArray<float>& Codebook = InMeta.ScaleCodebook;
		ParallelFor(NumSplats, [&](int32 Index)
		{
			const uint32 Pixel = Pixels[Index];
			OutSplats.Scales[Index] = FVector3f(
				FMath::Exp(Codebook[(Pixel >> 16) & 0xff]),
				FMath::Exp(Codebook[(Pixel >> 8) & 0xff]),
				FMath::Exp(Codebook[Pixel & 0xff]));
		});
	}

	// --- orientations ----------------------------------------------------
	{
		WebPLite::FImage Image;
		if (!DecodeImage(Source, QuatsFile, Image, OutError))
		{
			return false;
		}
		if (static_cast<int64>(Image.Width) * Image.Height < Count)
		{
			OutError = TEXT("rotation image is smaller than the declared splat count");
			return false;
		}

		const uint32* Pixels = Image.Pixels.data();
		const bool bVersion3 = InMeta.Version >= 3;
		const float InvSqrt2 = 1.0f / FMath::Sqrt(2.0f);

		ParallelFor(NumSplats, [&](int32 Index)
		{
			const uint32 Pixel = Pixels[Index];
			const float R = static_cast<float>((Pixel >> 16) & 0xff);
			const float G = static_cast<float>((Pixel >> 8) & 0xff);
			const float B = static_cast<float>(Pixel & 0xff);
			const float A = static_cast<float>((Pixel >> 24) & 0xff);

			float Qw, Qx, Qy, Qz;

			if (bVersion3)
			{
				// 24 bit exponential map: p in the unit ball, 180 degrees on the sphere.
				const float Px = (R - 128.0f) / 127.0f;
				const float Py = (G - 128.0f) / 127.0f;
				const float Pz = (B - 128.0f) / 127.0f;
				const float Length = FMath::Sqrt(Px * Px + Py * Py + Pz * Pz);
				const float Theta = (PI * 0.5f) * Length;
				const float K = Length > KINDA_SMALL_NUMBER ? FMath::Sin(Theta) / Length : 0.0f;
				Qw = FMath::Cos(Theta);
				Qx = Px * K;
				Qy = Py * K;
				Qz = Pz * K;
			}
			else
			{
				// 26 bit smallest-three, components quantised to [-sqrt(2)/2, sqrt(2)/2].
				const float C0 = (R / 255.0f - 0.5f) * 2.0f * InvSqrt2;
				const float C1 = (G / 255.0f - 0.5f) * 2.0f * InvSqrt2;
				const float C2 = (B / 255.0f - 0.5f) * 2.0f * InvSqrt2;
				const int32 Mode = FMath::Clamp(FMath::RoundToInt(A) - 252, 0, 3);
				const float Missing = FMath::Sqrt(FMath::Max(0.0f, 1.0f - (C0 * C0 + C1 * C1 + C2 * C2)));

				switch (Mode)
				{
				case 0: Qw = Missing; Qx = C0; Qy = C1; Qz = C2; break;
				case 1: Qw = C0; Qx = Missing; Qy = C1; Qz = C2; break;
				case 2: Qw = C0; Qx = C1; Qy = Missing; Qz = C2; break;
				default: Qw = C0; Qx = C1; Qy = C2; Qz = Missing; break;
				}
			}

			FQuat4f Quat(Qx, Qy, Qz, Qw);
			Quat.Normalize();
			OutSplats.Orientations[Index] = Quat;
		});
	}

	// --- colour and opacity ----------------------------------------------
	{
		WebPLite::FImage Image;
		if (!DecodeImage(Source, Sh0File, Image, OutError))
		{
			return false;
		}
		if (static_cast<int64>(Image.Width) * Image.Height < Count)
		{
			OutError = TEXT("colour image is smaller than the declared splat count");
			return false;
		}

		const uint32* Pixels = Image.Pixels.data();
		const TArray<float>& Codebook = InMeta.Sh0Codebook;
		const bool bVersion3 = InMeta.Version >= 3;

		ParallelFor(NumSplats, [&](int32 Index)
		{
			const uint32 Pixel = Pixels[Index];
			const float R = 0.5f + Codebook[(Pixel >> 16) & 0xff] * kSH_C0;
			const float G = 0.5f + Codebook[(Pixel >> 8) & 0xff] * kSH_C0;
			const float B = 0.5f + Codebook[Pixel & 0xff] * kSH_C0;
			const float AlphaByte = static_cast<float>((Pixel >> 24) & 0xff);

			// v2 stores opacity directly in 0..1, v3 stores sqrt(opacity) against 204.
			const float Opacity = bVersion3
				? FMath::Square(AlphaByte / 204.0f)
				: AlphaByte / 255.0f;

			OutSplats.ColorsAndOpacities[Index] = FVector4f(
				FMath::Max(R, 0.0f), FMath::Max(G, 0.0f), FMath::Max(B, 0.0f), Opacity);
		});
	}

	OutSplats.Count = Count;
	return true;
}

#endif // WITH_EDITOR
