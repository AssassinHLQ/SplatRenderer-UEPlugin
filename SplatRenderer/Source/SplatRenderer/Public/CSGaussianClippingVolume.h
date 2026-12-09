#pragma once 

#include "CoreMinimal.h"
#include "GameplayTagContainer.h"
#include "GameFramework/Volume.h"

#include "GaussianSplatClipping.h"


#include "CSGaussianClippingVolume.generated.h"


/**
 * 裁剪框：把框里的模型挖掉（比如切掉一面墙看屋内）。
 * 用法：从「放置 Actor」里拖出来，调好大小和位置就行。
 */
UCLASS(hidecategories = (Collision, Attachment, Physics, Volume, Brush, BrushBuilder), meta = (DisplayName = "泼溅裁剪框"))
class SPLATRENDERER_API ACSGaussianClippingVolume : public AVolume
{
	GENERATED_BODY()
public:

	/** 关掉后这个框不起作用，但还留在场景里。 */
	UPROPERTY(EditAnywhere, Category="泼溅裁剪框", meta = (DisplayName = "启用"))
	bool bEnabled = true;

	/** 框里框外怎么算「要裁掉」。看下面的选项说明。 */
	UPROPERTY(EditAnywhere, Category = "泼溅裁剪框", meta = (DisplayName = "怎么裁"))
	EGaussianSplatClippingVolumeMode Mode = EGaussianSplatClippingVolumeMode::ClipAllInside;

	/** 框的形状。方框可以随便拉伸，球只能等比缩放。 */
	UPROPERTY(EditAnywhere, Category = "泼溅裁剪框", meta = (DisplayName = "框的形状"))
	EGaussianSplatClippingVolumeShape Shape = EGaussianSplatClippingVolumeShape::Box;

	/** 几个框叠在一起时谁说了算。数字大的优先。 */
	UPROPERTY(EditAnywhere, Category = "泼溅裁剪框", meta = (DisplayName = "优先级（大的优先）"))
	int32 Priority = 0;

	/** 只有带这些标签的模型才会被这个框裁。留空 = 场景里所有模型都受影响。 */
	UPROPERTY(EditAnywhere, Category = "泼溅裁剪框", DisplayName="只裁带这些标签的模型")
	FGameplayTagContainer ClippingTags;

	/** 关掉 = 标签沾边就算；打开 = 标签必须一模一样才算。 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "泼溅裁剪框", DisplayName = "标签必须一模一样")
	bool bClippingTagsExactMatchOnly = false;

private:
	// Used for maintaining uniform scale in sphere mode
	FVector PreviousScale{ };

	// Sphere shape only works with uniform scale. Therefore, scale is forced to be uniform when spherical mode
	void ApplyUniformScale(const FVector& DeltaScale);

public:
	ACSGaussianClippingVolume();

	//~ Begin UObject interface
	virtual void OnConstruction(const FTransform& Transform) override;
	virtual void BeginDestroy() override;

#if WITH_EDITOR
	virtual void PostEditMove(bool bFinished) override;
	virtual void EditorApplyScale(const FVector& DeltaScale, const FVector* PivotLocation, bool bAltDown, bool bShiftDown, bool bCtrlDown) override;
	virtual void PostEditChangeProperty(struct FPropertyChangedEvent& PropertyChangedEvent) override;
#endif
	//~ End UObject interface

	void PopulateClippingVolumeProxy(FGSClippingVolumeProxy& OutProxy) const;

	// Will force all splats to re-evaluate their culling
	// Call when programatically moving culling volumes
	void MarkClippingStateDirty() const;
};
