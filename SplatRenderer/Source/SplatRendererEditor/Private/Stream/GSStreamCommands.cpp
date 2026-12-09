// Copyright (c) 2026 Splat Renderer contributors.
// SPDX-License-Identifier: MIT
//
// Editor commands for the streaming path:
//
//   Splat.BuildStreamPack <input> <output.gsp> [TargetNodeSplats] [MaxLods] [LccLod]
//   Splat.TestStream <pack.gsp> [Budget]
//   Splat.TestStreamComponent <pack.gsp> [Budget]
//
// The first converts any importable splat file into a stream pack; the other two
// validate the pack and the runtime component without a viewport.

#include "CoreMinimal.h"

#if WITH_EDITOR

#include "CSGaussianComponent.h"
#include "CSGaussianSplatAsset.h"
#include "CSGaussianSplatImportData.h"
#include "CSGaussianStreamComponent.h"
#include "GSStreamPack.h"
#include "GSStreamPackBuilder.h"
#include "GSplatImporter.h"

#include "Editor.h"
#include "Engine/World.h"
#include "GaussianData.h"

#include <happly.h>
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "Misc/Paths.h"

DEFINE_LOG_CATEGORY_STATIC(LogGSStreamCommand, Log, All);

namespace
{
	FString CleanArgument(const FString& In)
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

	void BuildStreamPackCommand(const TArray<FString>& Args)
	{
		if (Args.Num() < 2)
		{
			UE_LOG(LogGSStreamCommand, Error,
				TEXT("用法: Splat.BuildStreamPack <要打包的文件> <输出.gsp> [每块多少点=65536] [最多几档清晰度=5] [LCC档位=自动]\n"
				     "    例: Splat.BuildStreamPack D:/city.ply D:/city.gsp\n"
				     "    .ply 会边读边打包、不占内存，超大场景也能打；其他格式要先整个读进内存。"));
			return;
		}

		const FString InputPath = CleanArgument(Args[0]);
		const FString OutputPath = CleanArgument(Args[1]);

		SplatStream::FBuildSettings Settings;
		if (Args.Num() > 2)
		{
			Settings.TargetNodeSplats = FCString::Atoi(*CleanArgument(Args[2]));
		}
		if (Args.Num() > 3)
		{
			Settings.MaxLods = FCString::Atoi(*CleanArgument(Args[3]));
		}
		const int32 LccLod = Args.Num() > 4 ? FCString::Atoi(*CleanArgument(Args[4])) : 0;

		SplatStream::FBuildStats Stats;
		FString Error;
		bool bBuilt = false;

		// A PLY can be packed without ever loading it: bounds pass, bucketing pass
		// and one pass per spatial cell. This is the path that scales to hundreds
		// of millions of splats (and beyond) on a normal workstation.
		if (FPaths::GetExtension(InputPath).ToLower() == TEXT("ply"))
		{
			SplatStream::FStreamTransform Transform;
			Transform.ScaleFactor = 100.0f;
			Transform.Swizzle[0] = 2; // Z
			Transform.Swizzle[1] = 0; // X
			Transform.Swizzle[2] = 4; // -Y
			Transform.bGammaCorrection = false;
			Transform.bOpacityAsAlpha = false;

			const double StreamStart = FPlatformTime::Seconds();
			bBuilt = SplatStream::BuildPackFromPly(InputPath, OutputPath, Settings, Transform, Stats, Error);

			if (bBuilt)
			{
				UE_LOG(LogGSStreamCommand, Display, TEXT("Packed '%s' in %.1fs without loading the scene"),
					*FPaths::GetCleanFilename(InputPath), FPlatformTime::Seconds() - StreamStart);
			}
			else
			{
				UE_LOG(LogGSStreamCommand, Warning,
					TEXT("Streaming PLY build failed (%s); falling back to the in-memory importer."), *Error);
				Error.Reset();
			}
		}

		if (!bBuilt)
		{
			UCSGaussianSplatImportData* ImportOptions = NewObject<UCSGaussianSplatImportData>();
			ImportOptions->AddToRoot();

			// Commandlets have no import dialog, so pick sane defaults: metres to
			// centimetres, Z-up swizzle, no normals (the pack can still carry them).
			ImportOptions->ScaleFactor = 100.0f;
			ImportOptions->Swizzle = { ECSGSplatSwizzleAxis::Z, ECSGSplatSwizzleAxis::X, ECSGSplatSwizzleAxis::Yn };
			ImportOptions->bEstimateNormals = false;
			ImportOptions->bPopulateMRWithDefault = false;
			ImportOptions->LccLod = LccLod;

			happly::PLYData* PlyData = nullptr;
			if (!GSplatImporter::ParseAny(InputPath, *ImportOptions, &PlyData))
			{
				UE_LOG(LogGSStreamCommand, Error, TEXT("Failed to parse '%s'"), *InputPath);
				if (PlyData) { delete PlyData; }
				ImportOptions->RemoveFromRoot();
				return;
			}

			FGaussianSplatData Source;
			const double ImportStart = FPlatformTime::Seconds();
			const bool bImported = GSplatImporter::ImportAny(*ImportOptions, InputPath, PlyData, Source);
			const double ImportSeconds = FPlatformTime::Seconds() - ImportStart;

			if (PlyData)
			{
				delete PlyData;
			}
			ImportOptions->RemoveFromRoot();

			if (!bImported)
			{
				UE_LOG(LogGSStreamCommand, Error, TEXT("Failed to import '%s'"), *InputPath);
				return;
			}

			UE_LOG(LogGSStreamCommand, Display, TEXT("Imported %u splats from '%s' in %.2fs"),
				Source.SplatCount, *FPaths::GetCleanFilename(InputPath), ImportSeconds);

			if (!SplatStream::BuildPack(Source, OutputPath, Settings, Stats, Error))
			{
				UE_LOG(LogGSStreamCommand, Error, TEXT("Build failed: %s"), *Error);
				return;
			}
		}

		// Reopen what we just wrote: a pack that does not read back is worthless.
		SplatStream::FPackReader Verify;
		if (!Verify.Open(OutputPath, Error))
		{
			UE_LOG(LogGSStreamCommand, Error, TEXT("The pack does not reopen: %s"), *Error);
			return;
		}

		UE_LOG(LogGSStreamCommand, Display, TEXT("--- stream pack report ---"));
		UE_LOG(LogGSStreamCommand, Display, TEXT("file            : %s"), *OutputPath);
		UE_LOG(LogGSStreamCommand, Display, TEXT("source splats   : %lld"), Stats.SourceSplats);
		UE_LOG(LogGSStreamCommand, Display, TEXT("kept splats     : %lld"), Stats.KeptSplats);
		UE_LOG(LogGSStreamCommand, Display, TEXT("stored splats   : %lld (all LODs)"), Stats.StoredSplats);
		UE_LOG(LogGSStreamCommand, Display, TEXT("nodes           : %d"), Stats.NodeCount);
		UE_LOG(LogGSStreamCommand, Display, TEXT("max level       : %d"), Verify.GetMaxLevel());
		UE_LOG(LogGSStreamCommand, Display, TEXT("record stride   : %d bytes (normals: %s)"),
			Verify.GetRecordStride(), Verify.HasNormals() ? TEXT("yes") : TEXT("no"));
		UE_LOG(LogGSStreamCommand, Display, TEXT("file size       : %.1f MB"), static_cast<double>(Stats.FileBytes) / (1024.0 * 1024.0));
		UE_LOG(LogGSStreamCommand, Display, TEXT("build time      : %.2fs"), Stats.Seconds);
	}

	void TestStreamCommand(const TArray<FString>& Args)
	{
		if (Args.Num() < 1)
		{
			UE_LOG(LogGSStreamCommand, Error, TEXT("用法: Splat.TestStream <模型包.gsp> [最多同时装多少个点=6000000]"));
			return;
		}

		const FString Path = CleanArgument(Args[0]);
		const int32 Budget = Args.Num() > 1 ? FCString::Atoi(*CleanArgument(Args[1])) : 3000000;

		SplatStream::FPackReader Pack;
		FString Error;
		if (!Pack.Open(Path, Error))
		{
			UE_LOG(LogGSStreamCommand, Error, TEXT("%s"), *Error);
			return;
		}

		const FBox3f& Bounds = Pack.GetBounds();
		const FVector3f Center = Bounds.GetCenter();
		const float Extent = Bounds.GetExtent().Size();

		UE_LOG(LogGSStreamCommand, Display, TEXT("--- stream pack ---"));
		UE_LOG(LogGSStreamCommand, Display, TEXT("nodes           : %d"), Pack.GetNodeCount());
		UE_LOG(LogGSStreamCommand, Display, TEXT("splats          : %lld"), Pack.GetTotalSplats());
		UE_LOG(LogGSStreamCommand, Display, TEXT("bounds          : %s .. %s"), *Bounds.Min.ToString(), *Bounds.Max.ToString());

		int32 LodHistogram[SplatStream::MaxLods] = { 0 };
		for (int32 NodeIndex = 0; NodeIndex < Pack.GetNodeCount(); ++NodeIndex)
		{
			LodHistogram[FMath::Clamp(Pack.GetNode(NodeIndex).LodCount - 1, 0, SplatStream::MaxLods - 1)]++;
		}

		FString Histogram;
		for (int32 Lod = 0; Lod < SplatStream::MaxLods; ++Lod)
		{
			if (LodHistogram[Lod] > 0)
			{
				Histogram += FString::Printf(TEXT("%d->%d  "), Lod + 1, LodHistogram[Lod]);
			}
		}
		UE_LOG(LogGSStreamCommand, Display, TEXT("LOD chain sizes : %s"), *Histogram);

		// Walk the camera from outside the scene to the middle and report what the
		// policy would keep resident at each step.
		const FVector3f Directions[] =
		{
			FVector3f(1.0f, 0.0f, 0.0f),
			FVector3f(0.0f, 1.0f, 0.0f),
			FVector3f(0.0f, 0.0f, 1.0f),
		};

		for (const FVector3f& Direction : Directions)
		{
			for (float Distance : { Extent * 3.0f, Extent * 1.0f, 0.0f })
			{
				SplatStream::FSelectionParams Params;
				Params.ViewLocation = Center + Direction * Distance;
				Params.SplatBudget = Budget;
				Params.ViewportHeight = 1080.0f;
				Params.VerticalFovDegrees = 60.0f;

				const double Start = FPlatformTime::Seconds();
				TArray<SplatStream::FSelectedNode> Selected;
				SplatStream::SelectNodes(Pack, Params, Selected);

				int32 Total = 0;
				for (const SplatStream::FSelectedNode& Node : Selected)
				{
					Total += Node.SplatCount;
				}

				const double SelectMs = (FPlatformTime::Seconds() - Start) * 1000.0;

				UE_LOG(LogGSStreamCommand, Display,
					TEXT("view %s at %.0fcm: %d nodes, %d splats (select %.2fms)"),
					*Direction.ToString(), Distance, Selected.Num(), Total, SelectMs);
			}
		}

		// Read the most detailed node end to end to prove the payload decodes.
		int32 LargestNode = INDEX_NONE;
		uint32 LargestCount = 0;
		for (int32 NodeIndex = 0; NodeIndex < Pack.GetNodeCount(); ++NodeIndex)
		{
			if (Pack.GetNode(NodeIndex).Lods[0].Count > LargestCount)
			{
				LargestCount = Pack.GetNode(NodeIndex).Lods[0].Count;
				LargestNode = NodeIndex;
			}
		}

		if (LargestNode != INDEX_NONE)
		{
			FGaussianSplatData Data;
			const double Start = FPlatformTime::Seconds();
			if (Pack.ReadNode(LargestNode, 0, Data, Error))
			{
				UE_LOG(LogGSStreamCommand, Display,
					TEXT("read node %d: %u splats in %.2f ms, bounds %s"),
					LargestNode, Data.SplatCount, (FPlatformTime::Seconds() - Start) * 1000.0,
					*Data.GetBounds().GetBox().ToString());
			}
			else
			{
				UE_LOG(LogGSStreamCommand, Error, TEXT("ReadNode failed: %s"), *Error);
			}
		}
	}

	void TestStreamComponentCommand(const TArray<FString>& Args)
	{
		if (Args.Num() < 1)
		{
			UE_LOG(LogGSStreamCommand, Error, TEXT("用法: Splat.TestStreamComponent <模型包.gsp> [最多同时装多少个点=6000000]"));
			return;
		}

		if (!GEditor)
		{
			UE_LOG(LogGSStreamCommand, Error, TEXT("No editor world available."));
			return;
		}

		UWorld* World = GEditor->GetEditorWorldContext().World();
		if (!World)
		{
			UE_LOG(LogGSStreamCommand, Error, TEXT("No editor world available."));
			return;
		}

		const FString Path = CleanArgument(Args[0]);
		const int32 Budget = Args.Num() > 1 ? FCString::Atoi(*CleanArgument(Args[1])) : 3000000;

		AActor* Actor = World->SpawnActor<AActor>();
		if (!Actor)
		{
			UE_LOG(LogGSStreamCommand, Error, TEXT("Failed to spawn the test actor."));
			return;
		}

		UCSGaussianStreamComponent* Stream = NewObject<UCSGaussianStreamComponent>(Actor, TEXT("Stream"));
		Stream->PackPath = Path;
		Stream->SplatBudget = Budget;
		Stream->bLoadSynchronously = true;
		Stream->MaxLoadsPerUpdate = 64;
		Stream->EvictionDelay = 0;
		Stream->RegisterComponent();
		Actor->AddInstanceComponent(Stream);

		const int64 PackSplats = Stream->GetPackSplatCount();
		UE_LOG(LogGSStreamCommand, Display, TEXT("pack splats     : %lld"), PackSplats);

		const FVector ViewLocation = Actor->GetActorLocation();

		// Each pass loads at most MaxLoadsPerUpdate chunks, so keep ticking until
		// the resident set stops growing (that is what a real camera does).
		const double Start = FPlatformTime::Seconds();
		for (int32 Pass = 0; Pass < 12; ++Pass)
		{
			const int32 Before = Stream->GetResidentSplatCount();
			Stream->UpdateForView(ViewLocation + FVector(500.0f, 500.0f, 500.0f), 60.0f);
			UE_LOG(LogGSStreamCommand, Display, TEXT("pass %d: %d nodes, %d splats"),
				Pass, Stream->GetResidentNodeCount(), Stream->GetResidentSplatCount());

			if (Stream->GetResidentSplatCount() == Before && Stream->GetPendingNodeCount() == 0)
			{
				break;
			}
		}

		UE_LOG(LogGSStreamCommand, Display,
			TEXT("resident        : %d nodes, %d splats (budget %d), %.2f ms total"),
			Stream->GetResidentNodeCount(), Stream->GetResidentSplatCount(), Budget,
			(FPlatformTime::Seconds() - Start) * 1000.0);

		if (Stream->GetResidentNodeCount() == 0)
		{
			UE_LOG(LogGSStreamCommand, Error, TEXT("No nodes became resident - streaming is broken."));
		}

		if (Stream->GetResidentSplatCount() > Budget)
		{
			UE_LOG(LogGSStreamCommand, Error, TEXT("Resident splats exceeded the budget."));
		}

		// Pull the camera back until the scene is sub-pixel: everything should go.
		const float SceneExtent = static_cast<float>(Stream->Bounds.SphereRadius);
		Stream->UpdateForView(FVector(SceneExtent * 4000.0f, 0.0f, 0.0f), 60.0f);
		UE_LOG(LogGSStreamCommand, Display, TEXT("after far move  : %d nodes, %d splats"),
			Stream->GetResidentNodeCount(), Stream->GetResidentSplatCount());

		Stream->ClearStreamedNodes();
		Actor->Destroy();
	}
}

static FAutoConsoleCommand GBuildStreamPackCommand(
	TEXT("Splat.BuildStreamPack"),
	TEXT("Builds a .gsp stream pack: Splat.BuildStreamPack <input> <output.gsp> [TargetNodeSplats] [MaxLods] [LccLod]"),
	FConsoleCommandWithArgsDelegate::CreateStatic(&BuildStreamPackCommand));

static FAutoConsoleCommand GTestStreamCommand(
	TEXT("Splat.TestStream"),
	TEXT("Validates a .gsp pack: Splat.TestStream <pack.gsp> [Budget]"),
	FConsoleCommandWithArgsDelegate::CreateStatic(&TestStreamCommand));

static FAutoConsoleCommand GTestStreamComponentCommand(
	TEXT("Splat.TestStreamComponent"),
	TEXT("Spawns a streaming component and loads synchronously: Splat.TestStreamComponent <pack.gsp> [Budget]"),
	FConsoleCommandWithArgsDelegate::CreateStatic(&TestStreamComponentCommand));

#endif // WITH_EDITOR
