#pragma once 

#include "CoreMinimal.h"
#include "GameplayTagContainer.h"
#include "Math/OrientedBox.h"

#include "GaussianSplatClipping.generated.h"


/** 裁剪框怎么算「要裁掉」。 */
UENUM()
enum class EGaussianSplatClippingVolumeMode : uint8
{
	/** 整个模型都在框里才裁掉。最常用：切掉整个房间。 */
	ClipAllInside = 0 UMETA(DisplayName = "模型整个在框里才裁掉"),
	/** 模型有一部分伸进框里就裁掉。适合切掉伸出来的墙皮。 */
	ClipAnyInside     UMETA(DisplayName = "模型有一点在框里就裁掉"),
	/** 整个模型都在框外才裁掉。 */
	ClipAllOutside    UMETA(DisplayName = "模型整个在框外才裁掉"),
	/** 模型有一部分在框外就裁掉。 */
	ClipAnyOutside    UMETA(DisplayName = "模型有一点在框外就裁掉"),
};

UENUM()
enum class EGaussianSplatClippingVolumeShape : uint8
{
	Box = 0 UMETA(DisplayName = "方框"),
	Sphere UMETA(DisplayName = "球"),
};


// Render thread representation of GS clipping volume
struct SPLATRENDERERCORE_API FGSClippingVolumeProxy
{
	EGaussianSplatClippingVolumeMode Mode = EGaussianSplatClippingVolumeMode::ClipAllInside;
	EGaussianSplatClippingVolumeShape Shape = EGaussianSplatClippingVolumeShape::Box;
	int32 Priority = 0;

	// OBB of clipping volume
	FOrientedBox OrientedBounds{ };

	FGameplayTagContainer Tags{ };
	bool bExactMatchOnly = false;
};


class SPLATRENDERERCORE_API IGSClippingVolumeContainerInterface
{
public:
	virtual ~IGSClippingVolumeContainerInterface() = default;

	virtual TArray<FGSClippingVolumeProxy> BuildClippingVolumeProxies() = 0;

	// If true, clipping will be re-evaluated on all splats
	// For use in cases where a clipping volume has been added or removed
	virtual bool GetForceClippingEvaluation() const = 0;

	virtual void MarkClippingDirtyFlags() = 0;
	virtual void ClearClippingDirtyFlags() = 0;
};
