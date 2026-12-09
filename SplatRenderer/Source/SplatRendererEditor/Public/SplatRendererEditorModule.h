#pragma once

#include "CoreMinimal.h"
#include "Modules/ModuleInterface.h"

#include "GSplatAssetTypeActions.h"
#include "GSplatCommponentAssetBroker.h"

DECLARE_LOG_CATEGORY_EXTERN(LogGSplatEditor, Log, All)

class ACSGaussianClippingVolume;


class FSplatRendererEditor : public FDefaultModuleImpl
{
public:
	virtual void StartupModule() override;
	virtual void ShutdownModule() override;

private:
	static void OnClippingVolumeNeedsBrushRebuild(ACSGaussianClippingVolume* ClippingVolume);

protected:
	TSharedPtr<FGSplatAssetTypeActions> GSplatAssetTypeActions;
	TSharedPtr<FGSplatCommponentAssetBroker> ComponentAssetBroker;

	FDelegateHandle ToolMenuStartupCallbackHandle;

};
