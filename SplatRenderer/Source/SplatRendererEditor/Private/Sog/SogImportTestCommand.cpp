// Copyright (c) 2026 Splat Renderer contributors.
// SPDX-License-Identifier: MIT
//
// Editor console commands used to validate the SOG import path end to end:
//
//   Splat.ImportSog <path-to.sog> [asset-name]
//
// Creates a Gaussian Splat Data asset under /Game/Splats, then reimports it with
// "Estimate Normals" enabled so the relighting path is exercised as well.
// Runs unattended (no import dialog), which is what automated import relies on.

#include "CoreMinimal.h"

#if WITH_EDITOR

#include "CSGaussianSplatAsset.h"
#include "CSGaussianSplatImportData.h"
#include "GSplatFactory.h"
#include "Sog/SogReader.h"

#include "AssetToolsModule.h"
#include "AssetImportTask.h"
#include "EditorReimportHandler.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"

DEFINE_LOG_CATEGORY_STATIC(LogSplatRendererImportTest, Log, All);

namespace
{
	FString SanitiseToken(const FString& In)
	{
		FString Out = In;
		Out.TrimStartAndEndInline();
		Out.RemoveFromStart(TEXT("\""));
		Out.RemoveFromEnd(TEXT("\""));
		Out.RemoveFromEnd(TEXT(";"));
		Out.RemoveFromEnd(TEXT(","));
		Out.TrimEndInline();
		return Out;
	}

	void LogAssetState(const TCHAR* Stage, const UCSGaussianSplatAsset* Asset)
	{
		if (!Asset)
		{
			UE_LOG(LogSplatRendererImportTest, Error, TEXT("[%s] asset is null"), Stage);
			return;
		}

		const FGaussianSplatData& Splats = Asset->Splats;
		const FBoxSphereBounds& Bounds = Splats.GetBounds();

		UE_LOG(LogSplatRendererImportTest, Display, TEXT("[%s] asset=%s splats=%u normals=%d mr=%d relight=%d"),
			Stage, *Asset->GetName(), Splats.SplatCount,
			Splats.bHasNormals ? 1 : 0, Splats.bHasMetallicRoughness ? 1 : 0,
			Splats.SupportsRelighting() ? 1 : 0);
		UE_LOG(LogSplatRendererImportTest, Display, TEXT("[%s] bounds origin=%s extent=%s"),
			Stage, *Bounds.Origin.ToString(), *Bounds.BoxExtent.ToString());

		if (Splats.Normals.Num() > 0)
		{
			const FVector3f& Normal = Splats.Normals[0];
			const float Length = Normal.Size();
			UE_LOG(LogSplatRendererImportTest, Display, TEXT("[%s] normal[0]=%s length=%.4f"),
				Stage, *Normal.ToString(), Length);
			if (!FMath::IsNearlyEqual(Length, 1.0f, 0.01f))
			{
				UE_LOG(LogSplatRendererImportTest, Error, TEXT("[%s] estimated normal is not unit length"), Stage);
			}
		}

		if (Splats.Positions.Num() > 0)
		{
			UE_LOG(LogSplatRendererImportTest, Display, TEXT("[%s] pos[0]=%s scale[0]=%s opacity[0]=%.3f"),
				Stage, *Splats.Positions[0].ToString(), *Splats.Scales[0].ToString(),
				Splats.ZeroOrderHarmonicsCoefficientsAndOpacities[0].W);
		}
	}

	void ImportSogCommand(const TArray<FString>& Args)
	{
		if (Args.Num() < 1)
		{
			UE_LOG(LogSplatRendererImportTest, Error,
				TEXT("usage: Splat.ImportSog <path to .sog> [asset name]"));
			return;
		}

		const FString Path = SanitiseToken(Args[0]);
		const FString AssetName = Args.Num() > 1
			? SanitiseToken(Args[1])
			: FPaths::GetBaseFilename(Path);

		const double Start = FPlatformTime::Seconds();

		IAssetTools& AssetTools = FModuleManager::LoadModuleChecked<FAssetToolsModule>("AssetTools").Get();

		UAssetImportTask* Task = NewObject<UAssetImportTask>();
		Task->AddToRoot();
		Task->Filename = Path;
		Task->DestinationPath = TEXT("/Game/Splats");
		Task->DestinationName = AssetName;
		Task->bAutomated = true;
		Task->bReplaceExisting = true;
		Task->bSave = true;

		AssetTools.ImportAssetTasks({ Task });

		UCSGaussianSplatAsset* Asset = nullptr;
		for (UObject* Imported : Task->GetObjects())
		{
			Asset = Cast<UCSGaussianSplatAsset>(Imported);
			if (Asset)
			{
				break;
			}
		}
		Task->RemoveFromRoot();

		if (!Asset)
		{
			UE_LOG(LogSplatRendererImportTest, Error, TEXT("import produced no Gaussian Splat Data asset"));
			return;
		}

		UE_LOG(LogSplatRendererImportTest, Display, TEXT("imported in %.2f s"), FPlatformTime::Seconds() - Start);
		LogAssetState(TEXT("import"), Asset);

		// Now flip the SOG specific option and reimport, which exercises the
		// normal estimation path used to make SOG assets relightable.
		UCSGaussianSplatImportData* ImportData = Cast<UCSGaussianSplatImportData>(Asset->AssetImportData);
		if (!ImportData)
		{
			UE_LOG(LogSplatRendererImportTest, Error, TEXT("asset has no SOG import data"));
			return;
		}

		ImportData->bEstimateNormals = true;
		ImportData->bPopulateMRWithDefault = true;

		const double ReimportStart = FPlatformTime::Seconds();
		const bool bReimported = FReimportManager::Instance()->Reimport(Asset, /*bAskForNewFileIfMissing=*/false, /*bShowNotification=*/false);

		UE_LOG(LogSplatRendererImportTest, Display, TEXT("reimport (estimate normals) %s in %.2f s"),
			bReimported ? TEXT("succeeded") : TEXT("FAILED"), FPlatformTime::Seconds() - ReimportStart);

		LogAssetState(TEXT("reimport"), Asset);

		if (!Asset->Splats.SupportsRelighting())
		{
			UE_LOG(LogSplatRendererImportTest, Error,
				TEXT("asset still does not support relighting after normal estimation"));
		}
	}

	FAutoConsoleCommand GImportSogCommand(
		TEXT("Splat.ImportSog"),
		TEXT("Import a SOG bundle into /Game/Splats, then reimport with estimated normals. Usage: Splat.ImportSog <path> [name]"),
		FConsoleCommandWithArgsDelegate::CreateStatic(&ImportSogCommand));
}

#endif // WITH_EDITOR
