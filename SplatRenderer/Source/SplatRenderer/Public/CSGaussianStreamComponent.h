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
 * 用来显示超大场景（比如一亿个点的城市）。
 *
 * 场景放在硬盘上，镜头看到哪儿就加载哪儿，看不到的自动扔掉。
 * 所以硬盘上有十亿个点也没关系，同时只加载「最多同时装多少个点」那么多。
 *
 * 用法：先用 Splat.BuildStreamPack 命令把 PLY 打成 .gsp 包，
 * 再把这个组件加到 Actor 上，填好「模型包路径」。
 */
UCLASS(Blueprintable, ClassGroup = (Rendering), hidecategories = (Collision, Physics, Navigation), meta = (BlueprintSpawnableComponent, DisplayName = "大场景流式加载"))
class SPLATRENDERER_API UCSGaussianStreamComponent : public USceneComponent
{
	GENERATED_BODY()

public:
	UCSGaussianStreamComponent();

	/** 模型包文件的位置（.gsp 结尾）。用 Splat.BuildStreamPack 命令生成。 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "大场景流式加载", meta = (DisplayName = "模型包路径（.gsp）"))
	FString PackPath;

	/** 同时最多加载多少个点。越大越清晰，也越占显存。
	 *  6 GB 显存建议 600 万，24 GB 显存可以到 1000~1200 万。
	 *  这个数不能超过 r.Gaussians.MaxSplats。 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "大场景流式加载", meta = (ClampMin = "10000", DisplayName = "最多同时装多少个点"))
	int32 SplatBudget = 6000000;

	/** 超过这个距离的块就不加载了（厘米）。0 = 不限距离。 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "大场景流式加载", meta = (ClampMin = "0", DisplayName = "多远就不加载了（厘米，0=不限）"))
	float MaxDrawDistance = 0.0f;

	/** 离镜头多近的块用最清晰版本（屏幕上的像素半径）。
	 *  调大 = 近处更清晰，但更占点数；调小 = 省点数，近处会糊。 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "大场景流式加载", meta = (ClampMin = "8", DisplayName = "多近用最清晰的（像素）"))
	float FullDetailRadiusPx = 192.0f;

	/** 在屏幕上比这个还小的块干脆不画（像素）。调大能省点数，但远处会消失。 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "大场景流式加载", meta = (ClampMin = "0.1", DisplayName = "小到多少像素就不画了"))
	float MinRadiusPx = 1.0f;

	/** 按多高的窗口来估算「块在屏幕上多大」。一般填你的屏幕分辨率高度，比如 1080。 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "大场景流式加载", meta = (ClampMin = "120", DisplayName = "按多高的屏幕来算（像素）"))
	float AssumedViewportHeight = 1080.0f;

	/** 多久重新挑一次该加载哪些块（秒）。越小越跟手，但也越费性能。 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "大场景流式加载", meta = (ClampMin = "0.02", DisplayName = "多久重新挑一次（秒）"))
	float UpdateInterval = 0.25f;

	/** 每次最多新加载几块。调大加载快，但一帧内可能卡一下。 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "大场景流式加载", meta = (ClampMin = "1", ClampMax = "32", DisplayName = "每次最多新加载几块"))
	int32 MaxLoadsPerUpdate = 2;

	/** 一个块连续几次「不想要」才真的扔掉。
	 *  防止镜头在两块交界处来回晃时反复加载卸载。 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "大场景流式加载", meta = (ClampMin = "0", ClampMax = "16", DisplayName = "连续几次不要才扔掉"))
	int32 EvictionDelay = 2;

	/** 加载时卡住主线程等它读完（不走后台线程）。
	 *  只有跑自动化测试时才需要打开。 */
	UPROPERTY(EditAnywhere, AdvancedDisplay, Category = "大场景流式加载", meta = (DisplayName = "硬等加载完（会卡，仅测试用）"))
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

	/** 重新读一遍模型包。改了路径或者换了文件之后点一下。 */
	UFUNCTION(Category = "大场景流式加载", BlueprintCallable, CallInEditor, DisplayName = "重新加载模型包")
	void ReloadPack();

	/** 把已经加载的块全部扔掉。 */
	UFUNCTION(Category = "大场景流式加载", BlueprintCallable, CallInEditor, DisplayName = "清空已加载的块")
	void ClearStreamedNodes();

	/** 按给定的镜头位置立刻挑一次该加载哪些块。
	 *  开了「硬等加载完」的话会当场读完。 */
	UFUNCTION(Category = "大场景流式加载", BlueprintCallable, DisplayName = "按这个镜头位置更新一次")
	void UpdateForView(const FVector& ViewLocation, float VerticalFovDegrees = 60.0f);

	/** 现在已经加载了多少个点。 */
	UFUNCTION(Category = "大场景流式加载", BlueprintPure, DisplayName = "现在加载了多少个点")
	int32 GetResidentSplatCount() const;

	/** 现在已经加载了多少块。 */
	UFUNCTION(Category = "大场景流式加载", BlueprintPure, DisplayName = "现在加载了多少块")
	int32 GetResidentNodeCount() const;

	/** 还在排队等着加载的块数。 */
	UFUNCTION(Category = "大场景流式加载", BlueprintPure, DisplayName = "还有几块在排队")
	int32 GetPendingNodeCount() const { return PendingNodes.Num(); }

	/** 模型包里一共有多少个点。 */
	UFUNCTION(Category = "大场景流式加载", BlueprintPure, DisplayName = "模型包里总共有多少个点")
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
