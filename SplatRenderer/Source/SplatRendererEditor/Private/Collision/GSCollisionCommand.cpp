// Copyright (c) 2026 Splat Renderer contributors.
// SPDX-License-Identifier: MIT
//
//   Splat.GenerateCollision <splat file> [Voxel=5] [Opacity=0.1] [Fill=none|external|floor]
//                                       [FillSize=160] [Carve=height,radius] [Seed=x,y,z] [Smooth=2]
//
// Imports the file, builds a voxel collision mesh with the same knobs as
// splat-transform, attaches it to a splat component and then line traces through
// the result to prove the collision is actually queryable.

#include "CoreMinimal.h"

#if WITH_EDITOR

#include "CSGaussianComponent.h"
#include "CSGaussianSplatAsset.h"
#include "CSGaussianSplatImportData.h"
#include "GSplatImporter.h"

#include "Editor.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "Misc/Paths.h"

#include "CollisionQueryParams.h"

#include <happly.h>

DEFINE_LOG_CATEGORY_STATIC(LogGSCollisionCommand, Log, All);

namespace
{
	FString CleanCollisionArg(const FString& In)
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

	bool SplitKeyValue(const FString& Arg, FString& OutKey, FString& OutValue)
	{
		int32 Index = INDEX_NONE;
		if (!Arg.FindChar(TEXT('='), Index))
		{
			return false;
		}

		OutKey = Arg.Left(Index).ToLower();
		OutValue = Arg.Mid(Index + 1);
		return true;
	}

	void GenerateCollisionCommand(const TArray<FString>& Args)
	{
		if (Args.Num() < 1)
		{
			UE_LOG(LogGSCollisionCommand, Error,
				TEXT("用法: Splat.GenerateCollision <模型文件> [Voxel=格子大小厘米] [Opacity=多淡算没东西] ")
				TEXT("[Fill=补洞方式:none|external|floor] [FillSize=多大的缝要堵] [Carve=洞高,洞粗] [Seed=从哪掏x,y,z] [Smooth=磨圆几次]\n")
				TEXT("例（室内、要掏个能走的洞）: Splat.GenerateCollision D:/room.sog Fill=external Carve=160,20 Seed=0,0,100\n")
				TEXT("例（室外马路）: Splat.GenerateCollision D:/road.ply Fill=floor Voxel=30"));
			return;
		}

		if (!GEditor)
		{
			UE_LOG(LogGSCollisionCommand, Error, TEXT("No editor world available."));
			return;
		}

		UWorld* World = GEditor->GetEditorWorldContext().World();
		if (!World)
		{
			UE_LOG(LogGSCollisionCommand, Error, TEXT("No editor world available."));
			return;
		}

		const FString InputPath = CleanCollisionArg(Args[0]);

		UCSGaussianSplatImportData* Options = NewObject<UCSGaussianSplatImportData>();
		Options->AddToRoot();
		Options->ScaleFactor = 100.0f;
		Options->Swizzle = { ECSGSplatSwizzleAxis::Z, ECSGSplatSwizzleAxis::X, ECSGSplatSwizzleAxis::Yn };
		Options->LccLod = -1;

		happly::PLYData* PlyData = nullptr;
		if (!GSplatImporter::ParseAny(InputPath, *Options, &PlyData))
		{
			UE_LOG(LogGSCollisionCommand, Error, TEXT("Failed to parse '%s'"), *InputPath);
			Options->RemoveFromRoot();
			return;
		}

		FGaussianSplatData Data;
		const bool bImported = GSplatImporter::ImportAny(*Options, InputPath, PlyData, Data);
		if (PlyData)
		{
			delete PlyData;
		}
		Options->RemoveFromRoot();

		if (!bImported)
		{
			UE_LOG(LogGSCollisionCommand, Error, TEXT("Failed to import '%s'"), *InputPath);
			return;
		}

		FSGSCollisionSettings Settings;

		for (int32 Index = 1; Index < Args.Num(); ++Index)
		{
			FString Key;
			FString Value;
			if (!SplitKeyValue(CleanCollisionArg(Args[Index]), Key, Value))
			{
				continue;
			}

			if (Key == TEXT("voxel"))
			{
				Settings.VoxelSize = FCString::Atof(*Value);
			}
			else if (Key == TEXT("opacity"))
			{
				Settings.OpacityThreshold = FCString::Atof(*Value);
			}
			else if (Key == TEXT("fill"))
			{
				if (Value.Equals(TEXT("external"), ESearchCase::IgnoreCase))
				{
					Settings.FillMode = ECSGSplatCollisionFill::External;
				}
				else if (Value.Equals(TEXT("floor"), ESearchCase::IgnoreCase))
				{
					Settings.FillMode = ECSGSplatCollisionFill::Floor;
				}
				else
				{
					Settings.FillMode = ECSGSplatCollisionFill::None;
				}
			}
			else if (Key == TEXT("fillsize"))
			{
				Settings.FillSize = FCString::Atof(*Value);
			}
			else if (Key == TEXT("carve"))
			{
				FString Height;
				FString Radius;
				if (Value.Split(TEXT(","), &Height, &Radius))
				{
					Settings.bCarve = true;
					Settings.CarveHeight = FCString::Atof(*Height);
					Settings.CarveRadius = FCString::Atof(*Radius);
				}
			}
			else if (Key == TEXT("seed"))
			{
				FString X;
				FString Rest;
				if (Value.Split(TEXT(","), &X, &Rest))
				{
					FString Y;
					FString Z;
					if (Rest.Split(TEXT(","), &Y, &Z))
					{
						Settings.Seed = FVector(FCString::Atof(*X), FCString::Atof(*Y), FCString::Atof(*Z));
					}
				}
			}
			else if (Key == TEXT("smooth"))
			{
				Settings.SmoothIterations = FCString::Atoi(*Value);
			}
		}

		UCSGaussianSplatAsset* Asset = NewObject<UCSGaussianSplatAsset>();
		Asset->Splats = Data;
		Asset->AddToRoot();

		AActor* Actor = World->SpawnActor<AActor>();
		UCSGaussianComponent* Component = NewObject<UCSGaussianComponent>(Actor, TEXT("Splat"));
		Component->GaussianSplatAsset = Asset;
		Component->CollisionSettings = Settings;
		Component->RegisterComponent();
		Actor->AddInstanceComponent(Component);

		// Lift the whole rig far above the level: the editor world ships with a
		// landscape, and a downward ray at the origin would hit that instead of the
		// collision we are testing.
		Component->SetWorldLocation(FVector(0.0f, 0.0f, 200000.0f));

		const double Start = FPlatformTime::Seconds();
		Component->GenerateCollision();
		const int32 Triangles = Component->GetCollisionTriangleCount();

		UE_LOG(LogGSCollisionCommand, Display, TEXT("--- collision report ---"));
		UE_LOG(LogGSCollisionCommand, Display, TEXT("source          : %s"), *FPaths::GetCleanFilename(InputPath));
		UE_LOG(LogGSCollisionCommand, Display, TEXT("settings        : voxel %.1f cm, opacity %.2f, fill %d, fill size %.0f, carve %s, smooth %d"),
			Settings.VoxelSize, Settings.OpacityThreshold, static_cast<int32>(Settings.FillMode),
			Settings.FillSize, Settings.bCarve ? TEXT("yes") : TEXT("no"), Settings.SmoothIterations);
		UE_LOG(LogGSCollisionCommand, Display, TEXT("triangles       : %d"), Triangles);
		UE_LOG(LogGSCollisionCommand, Display, TEXT("build time      : %.2fs"), FPlatformTime::Seconds() - Start);

		if (Triangles == 0)
		{
			UE_LOG(LogGSCollisionCommand, Error, TEXT("Collision generation produced nothing."));
		}
		else
		{
			UE_LOG(LogGSCollisionCommand, Display, TEXT("physics body    : %s"),
				Component->HasCollisionBody() ? TEXT("present") : TEXT("MISSING"));

			// Use the collision mesh's own bounds, not the splat bounds: a road strip
			// inside a large footprint would otherwise be missed by every probe.
			const FBoxSphereBounds Local = Component->GetCollisionBounds();
			const FVector Base = Component->GetComponentLocation();
			const FVector Center = Base + Local.Origin;
			const FVector Extent = Local.BoxExtent;

			// Overlap test: does any queryable collision exist inside the scene bounds?
			FCollisionQueryParams OverlapParams(SCENE_QUERY_STAT(SplatCollisionOverlap), /*bTraceComplex*/ true);
			const bool bOverlap = World->OverlapAnyTestByChannel(
				Center, FQuat::Identity, ECC_WorldStatic,
				FCollisionShape::MakeBox(FVector(FMath::Max(Extent.X, 1.0f), FMath::Max(Extent.Y, 1.0f), FMath::Max(Extent.Z, 1.0f))),
				OverlapParams);

			UE_LOG(LogGSCollisionCommand, Display, TEXT("overlap test    : %s"), bOverlap ? TEXT("hit") : TEXT("no collision"));

			// A single ray can legitimately miss (a room's centre is air), so probe a
			// 5x5 grid across the footprint and report how many rays land.
			FCollisionQueryParams Params(SCENE_QUERY_STAT(SplatCollisionTest), /*bTraceComplex*/ true);
			int32 Hits = 0;
			int32 Rays = 0;
			const int32 GridSize = 32;
			FVector FirstHit = FVector::ZeroVector;

			for (int32 GX = 0; GX < GridSize; ++GX)
			{
				for (int32 GY = 0; GY < GridSize; ++GY)
				{
					const float AlphaX = GridSize > 1 ? (static_cast<float>(GX) / (GridSize - 1) - 0.5f) : 0.0f;
					const float AlphaY = GridSize > 1 ? (static_cast<float>(GY) / (GridSize - 1) - 0.5f) : 0.0f;

					const FVector Column = Center + FVector(AlphaX * Extent.X * 2.0f, AlphaY * Extent.Y * 2.0f, 0.0f);
					const FVector StartPoint = Column + FVector(0.0f, 0.0f, Extent.Z + 50.0f);
					const FVector EndPoint = Column - FVector(0.0f, 0.0f, Extent.Z + 50.0f);

					FHitResult Hit;
					++Rays;
					if (World->LineTraceSingleByChannel(Hit, StartPoint, EndPoint, ECC_WorldStatic, Params))
					{
						if (Hits == 0)
						{
							FirstHit = Hit.Location;
						}
						++Hits;
					}
				}
			}

			UE_LOG(LogGSCollisionCommand, Display, TEXT("vertical rays   : %d / %d hit%s"),
				Hits, Rays, Hits > 0 ? *FString::Printf(TEXT(" (first at %s)"), *FirstHit.ToString()) : TEXT(""));

			if (!bOverlap || Hits == 0)
			{
				UE_LOG(LogGSCollisionCommand, Error, TEXT("Collision body is not queryable."));
			}
		}

		Component->ClearCollision();
		Actor->Destroy();
		Asset->RemoveFromRoot();
	}
}

static FAutoConsoleCommand GGenerateCollisionCommand(
	TEXT("Splat.GenerateCollision"),
	TEXT("Builds a voxel collision mesh and verifies it with a line trace: Splat.GenerateCollision <file> [Voxel=5] [Opacity=0.1] [Fill=none|external|floor] [FillSize=160] [Carve=h,r] [Seed=x,y,z] [Smooth=2]"),
	FConsoleCommandWithArgsDelegate::CreateStatic(&GenerateCollisionCommand));

#endif // WITH_EDITOR
