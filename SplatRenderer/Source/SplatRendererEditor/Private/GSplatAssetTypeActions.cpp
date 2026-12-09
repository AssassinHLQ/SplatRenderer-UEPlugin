#include "GSplatAssetTypeActions.h"
#include "CSGaussianSplatAsset.h"

UClass* FGSplatAssetTypeActions::GetSupportedClass() const
{
	return UCSGaussianSplatAsset::StaticClass();
}

FText FGSplatAssetTypeActions::GetName() const
{
   return INVTEXT("Gaussian Splat Data");
}

FColor FGSplatAssetTypeActions::GetTypeColor() const
{
	return FColor::Orange;
}

uint32 FGSplatAssetTypeActions::GetCategories()
{
	return EAssetTypeCategories::FX;
}

