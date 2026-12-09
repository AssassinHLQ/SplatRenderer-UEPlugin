// Copyright (c) 2026 Splat Renderer contributors.
// SPDX-License-Identifier: MIT
//
// Streams a GSP pack into the renderer: picks the chunks the camera can resolve,
// loads them at the right LOD, and drops the ones that fall outside the budget.

#pragma once

#include "CoreMinimal.h"
#include "Components/SceneComponent.h"
#include "GSStreamPack.h"

#include "CSGaussianStreamComponent.generated.h"

class UCSGaussianComponent;
class UCSGaussianSplatAsset;
struct FGaussianSplatData;


USTRUCT()
struct FGSStreamedNode
{
	GENERATED_BODY()

	UPROPERTY(Transient)
	TObjectPtr<UCSGaussianComponent> Component = nullptr;

	UPROPERTY(Transient)
	TObjectPtr<UCSGaussianSplatAsset> Asset = nullptr;

	UPROPERTY(Transient)
	int32 NodeIndex = INDEX_NONE;

	UPROPERTY(Transient)
	int32 Lod = 0;

	UPROPERTY(Transient)
	int32 SplatCount = 0;

	/** Screen radius from the last selection pass. */
	UPROPERTY(Transient)
	float Priority = 0.0f;

	/** Consecutive updates that did not want this node. */
	UPROPERTY(Transient)
	int32 MissedUpdates = 0;
};


/**
 * Renders a GSP stream pack with a bounded working set.
 *
 * Every resident chunk is its own primitive (a UCSGaussianComponent with a
 * transient asset), which keeps GPU uploads incremental: loading a chunk only
 * uploads that chunk. The component itself owns no geometry.
 *
 * A pack can describe far more splats than fit in memory - the budget decides
 * how many are resident at once, and the LOD policy decides how much detail each
 * chunk gets. 100M splat scenes are expected to run with a budget of a few
 * million.
 */
UCLASS(Blueprintable, ClassGroup = (Rendering), hidecategories = (Collision, Physics, Navigation), meta = (BlueprintSpawnableComponent))
class SPLATRENDERER_API UCSGaussianStreamComponent : public USceneComponent
{
	GENERATED_BODY()

public:
	UCSGaussianStreamComponent();

	/** .gsp pack produced by the Splat.BuildStreamPack command. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Gaussian Stream")
	FString PackPath;

	/** Maximum number of splats kept resident. Must stay below r.Gaussians.MaxSplats. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Gaussian Stream", meta = (ClampMin = "10000"))
	int32 SplatBudget = 6000000;

	/** Loaded chunks within this radius are kept. 0 disables the cutoff. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Gaussian Stream", meta = (ClampMin = "0"))
	float MaxDrawDistance = 0.0f;

	/** Screen radius at which a chunk is drawn at full detail. Larger values keep
	 *  more detail on screen and cost more splats. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Gaussian Stream", meta = (ClampMin = "8"))
	float FullDetailRadiusPx = 192.0f;

	/** Chunks with a smaller on-screen radius than this are not drawn at all. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Gaussian Stream", meta = (ClampMin = "0.1"))
	float MinRadiusPx = 1.0f;

	/** Viewport height used to convert chunk size to pixels. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Gaussian Stream", meta = (ClampMin = "120"))
	float AssumedViewportHeight = 1080.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Gaussian Stream", meta = (ClampMin = "0.02"))
	float UpdateInterval = 0.25f;

	/** New chunks loaded per update. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Gaussian Stream", meta = (ClampMin = "1", ClampMax = "32"))
	int32 MaxLoadsPerUpdate = 2;

	/** Updates a chunk must be unwanted before it is dropped. Avoids thrashing
	 *  when the camera hovers on a chunk boundary. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Gaussian Stream", meta = (ClampMin = "0", ClampMax = "16"))
	int32 EvictionDelay = 2;

	/** Blocks on each chunk read instead of using worker threads. Only useful for
	 *  automated tests and commandlets. */
	UPROPERTY(EditAnywhere, AdvancedDisplay, Category = "Gaussian Stream")
	bool bLoadSynchronously = false;

	//~ Begin UActorComponent Interface
	virtual void OnRegister() override;
	virtual void OnUnregister() override;
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;
	virtual void OnComponentDestroyed(bool bDestroyingHierarchy) override;
	//~ End UActorComponent Interface

	//~ Begin USceneComponent Interface
	virtual FBoxSphereBounds CalcBounds(const FTransform& LocalToWorld) const override;
	//~ End USceneComponent Interface

	UFUNCTION(Category = "Gaussian Stream", BlueprintCallable, CallInEditor)
	void ReloadPack();

	UFUNCTION(Category = "Gaussian Stream", BlueprintCallable, CallInEditor)
	void ClearStreamedNodes();

	/** Runs one selection pass for the given view position. Loads synchronously
	 *  when bLoadSynchronously is set. */
	UFUNCTION(Category = "Gaussian Stream", BlueprintCallable)
	void UpdateForView(const FVector& ViewLocation, float VerticalFovDegrees = 60.0f);

	UFUNCTION(Category = "Gaussian Stream", BlueprintPure)
	int32 GetResidentSplatCount() const;

	UFUNCTION(Category = "Gaussian Stream", BlueprintPure)
	int32 GetResidentNodeCount() const;

	UFUNCTION(Category = "Gaussian Stream", BlueprintPure)
	int32 GetPendingNodeCount() const { return PendingNodes.Num(); }

	/** Total splats the pack holds, as declared by its header. */
	UFUNCTION(Category = "Gaussian Stream", BlueprintPure)
	int64 GetPackSplatCount() const;

private:
	/** Runs the LOD policy for one view. */
	void BuildSelection(const FVector3f& ViewLocation, float VerticalFovDegrees, TArray<SplatStream::FSelectedNode>& OutNodes) const;

	/** Diffs a (budget trimmed, priority sorted) node set against what is resident. */
	void ApplySelection(TArray<SplatStream::FSelectedNode>& Selected);

	void RequestNode(int32 NodeIndex, int32 Lod, float Priority);
	void ApplyLoadedNode(int32 NodeIndex, int32 Lod, float Priority, FGaussianSplatData&& Data);
	void ReleaseNode(int32 ResidentIndex);
	void EvictToFit(int32 IncomingSplats);
	TArray<FVector3f> GetViewLocations() const;

private:
	TSharedPtr<SplatStream::FPackReader, ESPMode::ThreadSafe> Pack;

	UPROPERTY(Transient)
	TArray<FGSStreamedNode> ResidentNodes;

	TSet<int32> PendingNodes;
	TMap<int32, float> PendingPriorities;

	float TimeSinceUpdate = 0.0f;
	int32 LastSelectionSplats = 0;

	/** Bumped whenever the pack is reloaded so in-flight reads are discarded. */
	int32 Generation = 0;
};
