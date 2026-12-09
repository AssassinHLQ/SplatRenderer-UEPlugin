#include "CSGaussianComponent.h"

#include "GameplayTagsManager.h"
#include "GaussianSplatSceneProxy.h"
#include "GSWorldSubsystem.h"
#include "Components/BillboardComponent.h"

UCSGaussianComponent::UCSGaussianComponent()
{
	static ConstructorHelpers::FObjectFinder<UMaterial> MaterialFinder(TEXT("/SplatRenderer/Materials/M_SplatShadowMaterial.M_SplatShadowMaterial"));
	checkf(MaterialFinder.Succeeded(), TEXT("Could not find asset - plugin is not installed correctly."));
	ShadowMaterial = MaterialFinder.Object;

	ClippingTags.AddTag(UGameplayTagsManager::Get().RequestGameplayTag("SplatRenderer.ClippingVolumes.Default", false));

#if WITH_EDITORONLY_DATA
	bVisualizeComponent = true;

	static ConstructorHelpers::FObjectFinder<UTexture2D> SpriteFinder(TEXT("/SplatRenderer/Splidget.Splidget"));
	checkf(SpriteFinder.Succeeded(), TEXT("Could not find asset - plugin is not installed correctly."));
	SpriteTexture = SpriteFinder.Object;

#endif
}

#if WITH_EDITOR
void UCSGaussianComponent::PostEditChangeProperty(struct FPropertyChangedEvent& PropertyChangedEvent)
{
	Super::PostEditChangeProperty(PropertyChangedEvent);

	// Stops from crashing when adding splat as component in blueprint
	// TODO: Splat doesn't render in blueprint viewport though
	if (HasAnyFlags(RF_ClassDefaultObject) || !IsValid(this))
	{
		return;
	}

	bool bCullingDirty = false;

	FName PropertyName = PropertyChangedEvent.GetPropertyName();
	if (PropertyName == GET_MEMBER_NAME_CHECKED(UCSGaussianComponent, GaussianSplatAsset))
	{
		bCullingDirty = true;

		if (auto Prev = PrevGaussianSplatAsset.Pin())
		{
			Prev->OnAssetUpdate.RemoveDynamic(this, &UCSGaussianComponent::OnAssetUpdated);
		}
		PrevGaussianSplatAsset = GaussianSplatAsset;
		if (GaussianSplatAsset)
		{
			GaussianSplatAsset->OnAssetUpdate.AddDynamic(this, &UCSGaussianComponent::OnAssetUpdated);
		}
	}

	bCullingDirty |= PropertyName == GET_MEMBER_NAME_CHECKED(UCSGaussianComponent, SplatScaleMultiplier);
	bCullingDirty |= PropertyName == GET_MEMBER_NAME_CHECKED(UCSGaussianComponent, ClippingTags);
	bCullingDirty |= PropertyName == GET_MEMBER_NAME_CHECKED(UCSGaussianComponent, bClippingTagsExactMatchOnly);

	if (bCullingDirty)
	{
		MarkRenderStateDirty();
	}

	if (SpriteTexture && SpriteComponent)
	{
		SpriteComponent->SetSprite(SpriteTexture);
	}


}
#endif

void UCSGaussianComponent::OnRegister()
{
	Super::OnRegister();

	PrevGaussianSplatAsset = GaussianSplatAsset;
	if (GaussianSplatAsset)
	{
		GaussianSplatAsset->OnAssetUpdate.AddDynamic(this, &UCSGaussianComponent::OnAssetUpdated);
	}

	#if WITH_EDITOR
	if (SpriteTexture && SpriteComponent)
	{
		SpriteComponent->SetSprite(SpriteTexture);
	}
	#endif
}

void UCSGaussianComponent::OnUnregister()
{
	Super::OnUnregister();

	if (GaussianSplatAsset)
	{
		GaussianSplatAsset->OnAssetUpdate.RemoveDynamic(this, &UCSGaussianComponent::OnAssetUpdated);
	}
}

#if WITH_EDITOR
void UCSGaussianComponent::PostEditComponentMove(bool bFinished)
{
	Super::PostEditComponentMove(bFinished);

	MarkRenderStateDirty();
}
#endif


FPrimitiveSceneProxy* UCSGaussianComponent::CreateSceneProxy()
{
	return new FGaussianSplatSceneProxy(this);
}

FBoxSphereBounds UCSGaussianComponent::CalcBounds(const FTransform& LocalToWorld) const
{
	if (GaussianSplatAsset)
	{
		FBoxSphereBounds LocalBox = GaussianSplatAsset->Splats.GetBounds();

		// Transform to world space
		FBoxSphereBounds WorldBox = LocalBox.TransformBy(LocalToWorld);

		return FBoxSphereBounds(WorldBox);
	}

	return FBoxSphereBounds{ };
}

void UCSGaussianComponent::GetUsedMaterials(TArray<UMaterialInterface*>& OutMaterials, bool bGetDebugMaterials) const
{
	Super::GetUsedMaterials(OutMaterials, bGetDebugMaterials);
	
	//register material used for splats if any, this will propagate to proxy and permute shader with custom vertex factory.
	if (ShadowMaterial)
		OutMaterials.Add(ShadowMaterial);
}

void UCSGaussianComponent::ExportClippedSplat()
{
	if (UGSWorldSubsystem* WorldSubsystem = GetWorld()->GetSubsystem<UGSWorldSubsystem>())
	{
		WorldSubsystem->ExportClippedSplat(this);
	}
}

void UCSGaussianComponent::OnAssetUpdated()
{
	MarkRenderStateDirty();
}


ACSGaussianActor::ACSGaussianActor(const FObjectInitializer& Initializer)
	: Super(Initializer)
{
	GaussianSplatComponent = CreateDefaultSubobject<UCSGaussianComponent>(TEXT("GaussianSplatComponent"));
	RootComponent = GaussianSplatComponent;
}
