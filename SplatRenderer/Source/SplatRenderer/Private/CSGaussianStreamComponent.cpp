// Copyright (c) 2026 Splat Renderer contributors.
// SPDX-License-Identifier: MIT

#include "CSGaussianStreamComponent.h"

#include "CSGaussianComponent.h"
#include "CSGaussianSplatAsset.h"
#include "GaussianData.h"

#include "Async/Async.h"
#include "Camera/PlayerCameraManager.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Misc/Paths.h"

DEFINE_LOG_CATEGORY_STATIC(LogGSStream, Log, All);

UCSGaussianStreamComponent::UCSGaussianStreamComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.bStartWithTickEnabled = true;
	PrimaryComponentTick.TickGroup = TG_PrePhysics;
	bTickInEditor = true;
}

void UCSGaussianStreamComponent::OnRegister()
{
	Super::OnRegister();

	if (!Pack.IsValid() && !PackPath.IsEmpty())
	{
		ReloadPack();
	}
}

void UCSGaussianStreamComponent::OnUnregister()
{
	ClearStreamedNodes();
	Pack.Reset();

	Super::OnUnregister();
}

void UCSGaussianStreamComponent::OnComponentDestroyed(bool bDestroyingHierarchy)
{
	ClearStreamedNodes();
	Pack.Reset();

	Super::OnComponentDestroyed(bDestroyingHierarchy);
}

void UCSGaussianStreamComponent::ReloadPack()
{
	ClearStreamedNodes();
	Pack.Reset();
	++Generation;

	if (PackPath.IsEmpty())
	{
		return;
	}

	FString Resolved = PackPath;
	if (FPaths::IsRelative(Resolved))
	{
		Resolved = FPaths::Combine(FPaths::ProjectDir(), Resolved);
	}
	Resolved = FPaths::ConvertRelativePathToFull(Resolved);

	TSharedPtr<SplatStream::FPackReader, ESPMode::ThreadSafe> NewPack =
		MakeShared<SplatStream::FPackReader, ESPMode::ThreadSafe>();

	FString Error;
	if (!NewPack->Open(Resolved, Error))
	{
		UE_LOG(LogGSStream, Error, TEXT("Failed to open stream pack: %s"), *Error);
		return;
	}

	Pack = NewPack;

	UE_LOG(LogGSStream, Log, TEXT("Opened '%s': %lld splats in %d nodes (max level %d, %d bytes per record)"),
		*Resolved, Pack->GetTotalSplats(), Pack->GetNodeCount(), Pack->GetMaxLevel(), Pack->GetRecordStride());

	UpdateBounds();
}

void UCSGaussianStreamComponent::ClearStreamedNodes()
{
	for (FGSStreamedNode& Node : ResidentNodes)
	{
		if (Node.Component)
		{
			Node.Component->DestroyComponent();
		}
	}

	ResidentNodes.Reset();
	PendingNodes.Reset();
	PendingPriorities.Reset();
	LastSelectionSplats = 0;

	UpdateBounds();
}

int32 UCSGaussianStreamComponent::GetResidentSplatCount() const
{
	int32 Total = 0;
	for (const FGSStreamedNode& Node : ResidentNodes)
	{
		Total += Node.SplatCount;
	}
	return Total;
}

int32 UCSGaussianStreamComponent::GetResidentNodeCount() const
{
	return ResidentNodes.Num();
}

int64 UCSGaussianStreamComponent::GetPackSplatCount() const
{
	return Pack.IsValid() ? Pack->GetTotalSplats() : 0;
}

FBoxSphereBounds UCSGaussianStreamComponent::CalcBounds(const FTransform& LocalToWorld) const
{
	if (Pack.IsValid())
	{
		return FBoxSphereBounds(FBox(FVector(Pack->GetBounds().Min), FVector(Pack->GetBounds().Max))).TransformBy(LocalToWorld);
	}

	return FBoxSphereBounds(LocalToWorld.GetLocation(), FVector::ZeroVector, 0.0f);
}

TArray<FVector3f> UCSGaussianStreamComponent::GetViewLocations() const
{
	TArray<FVector3f> Locations;

	const UWorld* World = GetWorld();
	if (!World)
	{
		return Locations;
	}

	for (const FVector& Location : World->ViewLocationsRenderedLastFrame)
	{
		Locations.Add(FVector3f(Location));
	}

	if (Locations.Num() == 0)
	{
		if (const APlayerController* Controller = World->GetFirstPlayerController())
		{
			if (Controller->PlayerCameraManager)
			{
				Locations.Add(FVector3f(Controller->PlayerCameraManager->GetCameraLocation()));
			}
		}
	}

	if (Locations.Num() == 0)
	{
		Locations.Add(FVector3f(GetComponentLocation()));
	}

	return Locations;
}

void UCSGaussianStreamComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);

	if (!Pack.IsValid())
	{
		return;
	}

	TimeSinceUpdate += DeltaTime;
	if (TimeSinceUpdate < UpdateInterval)
	{
		return;
	}
	TimeSinceUpdate = 0.0f;

	// A split viewport has several cameras. Selecting for one and then the next
	// would make them fight over the budget, so merge first and apply once.
	const TArray<FVector3f> Views = GetViewLocations();

	TArray<SplatStream::FSelectedNode> Merged;
	TMap<int32, int32> MergedLookup;

	for (const FVector3f& View : Views)
	{
		TArray<SplatStream::FSelectedNode> Selected;
		BuildSelection(View, 60.0f, Selected);

		for (const SplatStream::FSelectedNode& Node : Selected)
		{
			if (const int32* Existing = MergedLookup.Find(Node.NodeIndex))
			{
				SplatStream::FSelectedNode& Target = Merged[*Existing];
				if (Node.Lod < Target.Lod)
				{
					Target.Lod = Node.Lod;
					Target.SplatCount = Node.SplatCount;
				}
				Target.Priority = FMath::Max(Target.Priority, Node.Priority);
			}
			else
			{
				MergedLookup.Add(Node.NodeIndex, Merged.Num());
				Merged.Add(Node);
			}
		}
	}

	ApplySelection(Merged);
}

void UCSGaussianStreamComponent::BuildSelection(const FVector3f& ViewLocation, float VerticalFovDegrees, TArray<SplatStream::FSelectedNode>& OutNodes) const
{
	OutNodes.Reset();

	if (!Pack.IsValid())
	{
		return;
	}

	SplatStream::FSelectionParams Params;
	Params.ViewLocation = ViewLocation;
	Params.VerticalFovDegrees = VerticalFovDegrees;
	Params.ViewportHeight = AssumedViewportHeight;
	Params.SplatBudget = SplatBudget;
	Params.MaxDrawDistance = MaxDrawDistance;
	Params.FullDetailRadiusPx = FullDetailRadiusPx;
	Params.MinRadiusPx = MinRadiusPx;

	SplatStream::SelectNodes(*Pack, Params, OutNodes);
}

void UCSGaussianStreamComponent::UpdateForView(const FVector& ViewLocation, float VerticalFovDegrees)
{
	TArray<SplatStream::FSelectedNode> Selected;
	BuildSelection(FVector3f(ViewLocation), VerticalFovDegrees, Selected);
	ApplySelection(Selected);
}

void UCSGaussianStreamComponent::ApplySelection(TArray<SplatStream::FSelectedNode>& Selected)
{
	if (!Pack.IsValid())
	{
		return;
	}

	// Several views were merged, so re-sort and re-trim to the budget.
	Selected.Sort([](const SplatStream::FSelectedNode& A, const SplatStream::FSelectedNode& B)
	{
		return A.Priority > B.Priority;
	});

	LastSelectionSplats = 0;
	{
		int32 Running = 0;
		int32 Keep = 0;
		for (; Keep < Selected.Num(); ++Keep)
		{
			if (Running + Selected[Keep].SplatCount > SplatBudget && Running > 0)
			{
				break;
			}
			Running += Selected[Keep].SplatCount;
			LastSelectionSplats += Selected[Keep].SplatCount;
		}
		Selected.SetNum(Keep);
	}

	TMap<int32, const SplatStream::FSelectedNode*> Wanted;
	Wanted.Reserve(Selected.Num());
	for (const SplatStream::FSelectedNode& Node : Selected)
	{
		Wanted.Add(Node.NodeIndex, &Node);
	}

	// Drop chunks that are no longer wanted, and reload chunks whose LOD changed.
	for (int32 Index = ResidentNodes.Num() - 1; Index >= 0; --Index)
	{
		FGSStreamedNode& Resident = ResidentNodes[Index];
		const SplatStream::FSelectedNode* const* Found = Wanted.Find(Resident.NodeIndex);

		if (!Found)
		{
			if (++Resident.MissedUpdates > EvictionDelay)
			{
				ReleaseNode(Index);
			}
			continue;
		}

		if ((*Found)->Lod != Resident.Lod)
		{
			ReleaseNode(Index);
			continue;
		}

		Resident.MissedUpdates = 0;
		Resident.Priority = (*Found)->Priority;
	}

	// Load what is missing, most important first (Selected is already sorted).
	int32 Loads = 0;
	for (const SplatStream::FSelectedNode& Node : Selected)
	{
		if (Loads >= MaxLoadsPerUpdate)
		{
			break;
		}

		const bool bResident = ResidentNodes.ContainsByPredicate([&Node](const FGSStreamedNode& Resident)
		{
			return Resident.NodeIndex == Node.NodeIndex;
		});

		if (bResident || PendingNodes.Contains(Node.NodeIndex))
		{
			continue;
		}

		RequestNode(Node.NodeIndex, Node.Lod, Node.Priority);
		++Loads;
	}

	UpdateBounds();
}

void UCSGaussianStreamComponent::RequestNode(int32 NodeIndex, int32 Lod, float Priority)
{
	if (!Pack.IsValid())
	{
		return;
	}

	PendingNodes.Add(NodeIndex);
	PendingPriorities.Add(NodeIndex, Priority);

	if (bLoadSynchronously)
	{
		FGaussianSplatData Data;
		FString Error;
		if (Pack->ReadNode(NodeIndex, Lod, Data, Error))
		{
			ApplyLoadedNode(NodeIndex, Lod, Priority, MoveTemp(Data));
		}
		else
		{
			UE_LOG(LogGSStream, Error, TEXT("Failed to read node %d LOD %d: %s"), NodeIndex, Lod, *Error);
			PendingNodes.Remove(NodeIndex);
			PendingPriorities.Remove(NodeIndex);
		}
		return;
	}

	TSharedPtr<SplatStream::FPackReader, ESPMode::ThreadSafe> LocalPack = Pack;
	TWeakObjectPtr<UCSGaussianStreamComponent> WeakThis(this);
	const int32 LocalGeneration = Generation;

	Async(EAsyncExecution::ThreadPool, [WeakThis, LocalPack, NodeIndex, Lod, Priority, LocalGeneration]()
	{
		TSharedPtr<FGaussianSplatData> Data = MakeShared<FGaussianSplatData>();
		FString Error;
		const bool bOk = LocalPack->ReadNode(NodeIndex, Lod, *Data, Error);

		if (!bOk)
		{
			UE_LOG(LogGSStream, Error, TEXT("Failed to read node %d LOD %d: %s"), NodeIndex, Lod, *Error);
		}

		AsyncTask(ENamedThreads::GameThread, [WeakThis, NodeIndex, Lod, Priority, LocalGeneration, bOk, Data]()
		{
			UCSGaussianStreamComponent* Component = WeakThis.Get();
			if (!Component || Component->Generation != LocalGeneration)
			{
				return;
			}

			if (!bOk)
			{
				Component->PendingNodes.Remove(NodeIndex);
				Component->PendingPriorities.Remove(NodeIndex);
				return;
			}

			Component->ApplyLoadedNode(NodeIndex, Lod, Priority, MoveTemp(*Data));
		});
	});
}

void UCSGaussianStreamComponent::ApplyLoadedNode(int32 NodeIndex, int32 Lod, float Priority, FGaussianSplatData&& Data)
{
	PendingNodes.Remove(NodeIndex);
	PendingPriorities.Remove(NodeIndex);

	if (Data.SplatCount == 0)
	{
		return;
	}

	if (ResidentNodes.ContainsByPredicate([NodeIndex](const FGSStreamedNode& Resident)
	{
		return Resident.NodeIndex == NodeIndex;
	}))
	{
		return;
	}

	if (static_cast<int32>(Data.SplatCount) > SplatBudget)
	{
		UE_LOG(LogGSStream, Warning,
			TEXT("Node %d holds %u splats, more than the whole budget (%d); skipping it."),
			NodeIndex, Data.SplatCount, SplatBudget);
		return;
	}

	EvictToFit(static_cast<int32>(Data.SplatCount));

	UCSGaussianSplatAsset* Asset = NewObject<UCSGaussianSplatAsset>(this, NAME_None, RF_Transient);
	Asset->Splats = Data;

	UCSGaussianComponent* Child = NewObject<UCSGaussianComponent>(this, NAME_None, RF_Transient);
	Child->GaussianSplatAsset = Asset;

#if WITH_EDITORONLY_DATA
	// Streaming chunks are not authored components, so they must not spawn the
	// editor billboard sprite that normal splat components get.
	Child->bVisualizeComponent = false;
#endif

	Child->SetMobility(EComponentMobility::Movable);
	Child->SetupAttachment(this);
	Child->RegisterComponent();

	FGSStreamedNode Resident;
	Resident.Component = Child;
	Resident.Asset = Asset;
	Resident.NodeIndex = NodeIndex;
	Resident.Lod = Lod;
	Resident.SplatCount = static_cast<int32>(Data.SplatCount);
	Resident.Priority = Priority;
	Resident.MissedUpdates = 0;
	ResidentNodes.Add(Resident);
}

void UCSGaussianStreamComponent::ReleaseNode(int32 ResidentIndex)
{
	if (!ResidentNodes.IsValidIndex(ResidentIndex))
	{
		return;
	}

	FGSStreamedNode& Node = ResidentNodes[ResidentIndex];
	if (Node.Component)
	{
		// Destroying the component releases its proxy, its index buffers and its
		// reference to the transient asset.
		Node.Component->DestroyComponent();
	}

	ResidentNodes.RemoveAt(ResidentIndex);
	UpdateBounds();
}

void UCSGaussianStreamComponent::EvictToFit(int32 IncomingSplats)
{
	if (SplatBudget <= 0)
	{
		return;
	}

	while (ResidentNodes.Num() > 0 && GetResidentSplatCount() + IncomingSplats > SplatBudget)
	{
		int32 Worst = 0;
		for (int32 Index = 1; Index < ResidentNodes.Num(); ++Index)
		{
			if (ResidentNodes[Index].Priority < ResidentNodes[Worst].Priority)
			{
				Worst = Index;
			}
		}

		ReleaseNode(Worst);
	}
}
