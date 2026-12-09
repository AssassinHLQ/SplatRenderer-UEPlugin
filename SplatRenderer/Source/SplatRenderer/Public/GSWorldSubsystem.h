

#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "CSGaussianComponent.h"
#include "GaussianSplatClipping.h"

#include "GSWorldSubsystem.generated.h"
/**
 * 
 */

class ACSGaussianClippingVolume;

UCLASS()
class SPLATRENDERER_API UGSWorldSubsystem : public UWorldSubsystem, public IGSClippingVolumeContainerInterface
{
	GENERATED_BODY()
public:
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;

	TWeakPtr<class FGSViewExtension> GetViewExtension() const { return GaussianRendererViewExtension; }

	void AddClippingVolume(const ACSGaussianClippingVolume* ClippingVolume);
	void RemoveClippingVolume(const ACSGaussianClippingVolume* ClippingVolume);

	//~ Begin IGSClippingVolumeContainerInterface
	virtual TArray<FGSClippingVolumeProxy> BuildClippingVolumeProxies() override;
	// Resets dirty flag when queried
	virtual bool GetForceClippingEvaluation() const override;
	virtual void MarkClippingDirtyFlags() override;
	virtual void ClearClippingDirtyFlags() override;
	//~ End IGSClippingVolumeContainerInterface

	void CleanClippingVolumesCollection();

	// Create a new splat asset by applying clipping volumes in the scene to an existing splat model
	// Don't call every frame as this will stall game thread on render thread
	void ExportClippedSplat(class UCSGaussianComponent* Component);

protected:
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;

private:
	TSharedPtr<class FGSViewExtension> GaussianRendererViewExtension;

	UPROPERTY()
	TArray<const ACSGaussianClippingVolume*> ClippingVolumes;
	bool bClippingVolumesDirty = false;
};
