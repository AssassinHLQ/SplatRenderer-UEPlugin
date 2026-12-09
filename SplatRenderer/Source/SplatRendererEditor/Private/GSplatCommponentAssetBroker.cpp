// Fill out your copyright notice in the Description page of Project Settings.


#include "GSplatCommponentAssetBroker.h"

#include "CSGaussianSplatAsset.h"
#include "CSGaussianComponent.h"


UClass* FGSplatCommponentAssetBroker::GetSupportedAssetClass()
{
	return UCSGaussianSplatAsset::StaticClass();
}

bool FGSplatCommponentAssetBroker::AssignAssetToComponent(UActorComponent* InComponent, UObject* InAsset)
{
    if (UCSGaussianComponent* Comp = Cast<UCSGaussianComponent>(InComponent))
    {
        UCSGaussianSplatAsset* Asset = Cast<UCSGaussianSplatAsset>(InAsset);
        if (Asset)
        {
            Comp->GaussianSplatAsset = Asset;
            return true;
        }
    }
    return false;

}

UObject* FGSplatCommponentAssetBroker::GetAssetFromComponent(UActorComponent* InComponent)
{
    if (UCSGaussianComponent* MyComp = Cast<UCSGaussianComponent>(InComponent))
    {
        return MyComp->GaussianSplatAsset;
    }
    return nullptr;
}
