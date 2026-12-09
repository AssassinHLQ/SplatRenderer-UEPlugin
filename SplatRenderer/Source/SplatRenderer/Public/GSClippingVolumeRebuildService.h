#pragma once

#include "CoreMinimal.h"

class ACSGaussianClippingVolume;
DECLARE_MULTICAST_DELEGATE_OneParam(FOnClippingVolumeNeedsBrushRebuild, ACSGaussianClippingVolume*);


class SPLATRENDERER_API FGSClippingVolumeRebuildService
{
public:
	static FOnClippingVolumeNeedsBrushRebuild& GetOnNeedsRebuild()
	{
		static FOnClippingVolumeNeedsBrushRebuild OnClippingVolumeNeedsBrushRebuild;
		return OnClippingVolumeNeedsBrushRebuild;
	}

	static void RequestRebuild(ACSGaussianClippingVolume* ClippingVolume)
	{
		GetOnNeedsRebuild().Broadcast(ClippingVolume);
	}
};
