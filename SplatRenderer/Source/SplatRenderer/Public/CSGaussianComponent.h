#pragma once

#include "CoreMinimal.h"
#include "GameplayTagContainer.h"
#include "Components/PrimitiveComponent.h"

#include "CSGaussianSplatAsset.h"

#include "CSGaussianComponent.generated.h"


UCLASS(Blueprintable, ClassGroup = (Rendering), hidecategories = (Collision, Physics, Navigation), meta=(BlueprintSpawnableComponent))
class SPLATRENDERER_API UCSGaussianComponent : public UPrimitiveComponent
{
	GENERATED_BODY()
public:

	//  TOD O: Need custom setter to make it BP-RW
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Gaussian Splats")
	TObjectPtr<UCSGaussianSplatAsset> GaussianSplatAsset = nullptr;


	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Gaussian Splats")
	float SplatScaleMultiplier = 1.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Gaussian Splats", AdvancedDisplay)
	UMaterialInterface* ShadowMaterial;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Gaussian Splats|Clipping", DisplayName="Tags")
	FGameplayTagContainer ClippingTags;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Gaussian Splats|Clipping", DisplayName="Exact Match Only")
	bool bClippingTagsExactMatchOnly = false;

public:

	UCSGaussianComponent();

	//~ Begin UObject Interface
#if WITH_EDITOR
	virtual void PostEditComponentMove(bool bFinished) override;
	virtual void PostEditChangeProperty(struct FPropertyChangedEvent& PropertyChangedEvent) override;
#endif
	//~ End UObject Interface

	//~ Begin UActorComponent Interface
	virtual void OnRegister() override;
	virtual void OnUnregister() override;
	//~ End UActorComponent Interface

	//~ Begin UPrimitiveComponent Interface
	virtual FPrimitiveSceneProxy* CreateSceneProxy() override;
	virtual FBoxSphereBounds CalcBounds(const FTransform& LocalToWorld) const override;
	virtual void GetUsedMaterials(TArray<UMaterialInterface*>& OutMaterials, bool bGetDebugMaterials = false) const override;
	//~ End UPrimitiveComponent Interface

	UFUNCTION(Category="Gaussian Splats", CallInEditor, DisplayName="Export Clipped Splat")
	void ExportClippedSplat();

private:
	UFUNCTION()
	void OnAssetUpdated();

private:
	TWeakObjectPtr<UCSGaussianSplatAsset> PrevGaussianSplatAsset = nullptr;

#if WITH_EDITORONLY_DATA
	UPROPERTY()
	UTexture2D* SpriteTexture;
#endif
};


UCLASS(Blueprintable)
class SPLATRENDERER_API ACSGaussianActor : public AActor
{
	GENERATED_UCLASS_BODY()

public:
	UPROPERTY(BlueprintReadOnly, VisibleAnywhere, Category = "Gaussian Splats", meta=(AllowPrivateAccess=true))
	TObjectPtr<UCSGaussianComponent> GaussianSplatComponent;
};
