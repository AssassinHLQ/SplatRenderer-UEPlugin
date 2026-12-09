// Copyright (c) 2026 Splat Renderer contributors.
// SPDX-License-Identifier: MIT
//
//   Splat.ImportSplat <file> [estimate-normals]
//
// Runs a file through the same parse + import path the content browser uses and
// reports what came out. Used to validate the format readers without a viewport.

#include "CoreMinimal.h"

#if WITH_EDITOR

#include "CSGaussianSplatImportData.h"
#include "GSplatImporter.h"
#include "GaussianData.h"

#include <happly.h>

#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "Misc/Paths.h"

DEFINE_LOG_CATEGORY_STATIC(LogGSFormatTest, Log, All);

namespace
{
	FString CleanFormatArgument(const FString& In)
	{
		FString Value = In;
		Value.TrimStartAndEndInline();
		Value.RemoveFromStart(TEXT("\""));
		Value.RemoveFromEnd(TEXT("\""));
		Value.RemoveFromEnd(TEXT(";"));
		Value.RemoveFromEnd(TEXT(","));
		Value.TrimEndInline();
		return Value;
	}

	void ImportSplatCommand(const TArray<FString>& Args)
	{
		if (Args.Num() < 1)
		{
			UE_LOG(LogGSFormatTest, Error, TEXT("用法: Splat.ImportSplat <模型文件> [estimate-normals=自己猜法线]"));
			return;
		}

		const FString Path = CleanFormatArgument(Args[0]);
		const bool bEstimateNormals = Args.Num() > 1 && CleanFormatArgument(Args[1]).Contains(TEXT("normals"));

		const GSplatImporter::EFormat Format = GSplatImporter::DetectFormat(Path);
		if (Format == GSplatImporter::EFormat::Unknown)
		{
			UE_LOG(LogGSFormatTest, Error, TEXT("Unsupported extension: %s"), *Path);
			return;
		}

		UCSGaussianSplatImportData* Options = NewObject<UCSGaussianSplatImportData>();
		Options->AddToRoot();

		// Match the content browser defaults for an unattended import.
		Options->ScaleFactor = 100.0f;
		Options->Swizzle = { ECSGSplatSwizzleAxis::Z, ECSGSplatSwizzleAxis::X, ECSGSplatSwizzleAxis::Yn };
		Options->bEstimateNormals = bEstimateNormals;
		Options->bPopulateMRWithDefault = bEstimateNormals;
		Options->LccLod = -1;

		happly::PLYData* PlyData = nullptr;
		const double ParseStart = FPlatformTime::Seconds();
		const bool bParsed = GSplatImporter::ParseAny(Path, *Options, &PlyData);
		const double ParseSeconds = FPlatformTime::Seconds() - ParseStart;

		if (!bParsed)
		{
			UE_LOG(LogGSFormatTest, Error, TEXT("Parse failed: %s"), *Path);
			if (PlyData) { delete PlyData; }
			Options->RemoveFromRoot();
			return;
		}

		FGaussianSplatData Splats;
		const double ImportStart = FPlatformTime::Seconds();
		const bool bImported = GSplatImporter::ImportAny(*Options, Path, PlyData, Splats);
		const double ImportSeconds = FPlatformTime::Seconds() - ImportStart;

		if (PlyData)
		{
			delete PlyData;
		}
		Options->RemoveFromRoot();

		if (!bImported)
		{
			UE_LOG(LogGSFormatTest, Error, TEXT("Import failed: %s"), *Path);
			return;
		}

		FVector3f Min(TNumericLimits<float>::Max());
		FVector3f Max(-TNumericLimits<float>::Max());
		float OpacityMin = 1.0f;
		float OpacityMax = 0.0f;

		for (int32 Index = 0; Index < static_cast<int32>(Splats.SplatCount); ++Index)
		{
			const FVector3f& Position = Splats.Positions[Index];
			Min = FVector3f(FMath::Min(Min.X, Position.X), FMath::Min(Min.Y, Position.Y), FMath::Min(Min.Z, Position.Z));
			Max = FVector3f(FMath::Max(Max.X, Position.X), FMath::Max(Max.Y, Position.Y), FMath::Max(Max.Z, Position.Z));

			const float Alpha = Splats.ZeroOrderHarmonicsCoefficientsAndOpacities[Index].W;
			OpacityMin = FMath::Min(OpacityMin, Alpha);
			OpacityMax = FMath::Max(OpacityMax, Alpha);
		}

		FString NormalLength = TEXT("n/a");
		if (Splats.Normals.Num() > 0)
		{
			NormalLength = FString::Printf(TEXT("%.4f"), Splats.Normals[0].Size());
		}

		UE_LOG(LogGSFormatTest, Display, TEXT("--- %s ---"), *FPaths::GetCleanFilename(Path));
		UE_LOG(LogGSFormatTest, Display, TEXT("splats          : %u"), Splats.SplatCount);
		UE_LOG(LogGSFormatTest, Display, TEXT("bounds          : %s .. %s"), *Min.ToString(), *Max.ToString());
		UE_LOG(LogGSFormatTest, Display, TEXT("opacity         : %.4f .. %.4f"), OpacityMin, OpacityMax);
		UE_LOG(LogGSFormatTest, Display, TEXT("normals / MR    : %d / %d (first normal length %s)"),
			Splats.bHasNormals ? 1 : 0, Splats.bHasMetallicRoughness ? 1 : 0, *NormalLength);
		UE_LOG(LogGSFormatTest, Display, TEXT("relighting      : %s"), Splats.SupportsRelighting() ? TEXT("yes") : TEXT("no"));
		UE_LOG(LogGSFormatTest, Display, TEXT("timing          : parse %.3fs, import %.3fs"), ParseSeconds, ImportSeconds);
	}
}

static FAutoConsoleCommand GImportSplatCommand(
	TEXT("Splat.ImportSplat"),
	TEXT("Imports a splat file through the content browser path: Splat.ImportSplat <file> [estimate-normals]"),
	FConsoleCommandWithArgsDelegate::CreateStatic(&ImportSplatCommand));

#endif // WITH_EDITOR
