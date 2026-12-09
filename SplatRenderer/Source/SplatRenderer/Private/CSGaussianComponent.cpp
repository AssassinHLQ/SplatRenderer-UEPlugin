#include "CSGaussianComponent.h"

#include "GameplayTagsManager.h"
#include "GaussianSplatSceneProxy.h"
#include "GSWorldSubsystem.h"
#include "Components/BillboardComponent.h"

#include "GSCollisionBuilder.h"
#include "ProceduralMeshComponent.h"
#include "Engine/CollisionProfile.h"
#include "Engine/World.h"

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

namespace
{
	SplatCollision::FSettings ToNativeSettings(const FSGSCollisionSettings& In)
	{
		SplatCollision::FSettings Out;
		Out.VoxelSize = In.VoxelSize;
		Out.OpacityThreshold = In.OpacityThreshold;
		Out.FillSize = In.FillSize;
		Out.bCarve = In.bCarve;
		Out.CarveHeight = In.CarveHeight;
		Out.CarveRadius = In.CarveRadius;
		Out.Seed = FVector3f(In.Seed);
		Out.SmoothIterations = In.SmoothIterations;

		switch (In.FillMode)
		{
		case ECSGSplatCollisionFill::External: Out.FillMode = SplatCollision::EFillMode::External; break;
		case ECSGSplatCollisionFill::Floor: Out.FillMode = SplatCollision::EFillMode::Floor; break;
		default: Out.FillMode = SplatCollision::EFillMode::None; break;
		}

		return Out;
	}
}

void UCSGaussianComponent::GenerateCollision()
{
	if (!GaussianSplatAsset)
	{
		UE_LOG(LogTemp, Warning, TEXT("生成碰撞失败：你还没给这个组件指定「要显示的模型」。"));
		return;
	}

	ClearCollision();

	SplatCollision::FMeshData Mesh;
	SplatCollision::FBuildResult Result;
	FString Error;

	if (!SplatCollision::BuildCollisionMesh(GaussianSplatAsset->Splats, ToNativeSettings(CollisionSettings), Mesh, Result, Error))
	{
		UE_LOG(LogTemp, Error, TEXT("生成碰撞失败：%s"), *Error);
		return;
	}

	UProceduralMeshComponent* MeshComponent = NewObject<UProceduralMeshComponent>(this, TEXT("SplatCollision"));
	MeshComponent->SetupAttachment(this);
	MeshComponent->RegisterComponent();
	MeshComponent->SetMobility(EComponentMobility::Movable);

	// Collision only: the splats draw the surface, this body just blocks.
	MeshComponent->bUseComplexAsSimpleCollision = true;
	MeshComponent->SetCollisionProfileName(UCollisionProfile::BlockAll_ProfileName);
	MeshComponent->SetVisibility(false);
	MeshComponent->SetHiddenInGame(true);

	TArray<FVector> Vertices;
	Vertices.Reserve(Mesh.Vertices.Num());
	for (const FVector3f& Vertex : Mesh.Vertices)
	{
		Vertices.Add(FVector(Vertex));
	}

	TArray<FVector> Normals;
	Normals.SetNumZeroed(Vertices.Num());

	TArray<FVector2D> UVs;
	TArray<FColor> Colors;
	TArray<FProcMeshTangent> Tangents;

	MeshComponent->CreateMeshSection(0, Vertices, Mesh.Triangles, Normals, UVs, Colors, Tangents, /*bCreateCollision*/ true);

	CollisionMesh = MeshComponent;
	GeneratedCollisionTriangles = Result.Triangles;
	CollisionBounds = FBoxSphereBounds(FBox(FVector(Result.Bounds.Min), FVector(Result.Bounds.Max)));

	UE_LOG(LogTemp, Log,
		TEXT("碰撞生成完了：%d 个实心格子（网格 %dx%dx%d），%d 个三角面，%d 个顶点，用时 %.2f 秒"),
		Result.SolidVoxels, Result.GridSize.X, Result.GridSize.Y, Result.GridSize.Z,
		Result.Triangles, Result.Vertices, Result.Seconds);
}

void UCSGaussianComponent::ClearCollision()
{
	if (CollisionMesh)
	{
		CollisionMesh->DestroyComponent();
		CollisionMesh = nullptr;
	}

	GeneratedCollisionTriangles = 0;
	CollisionBounds = FBoxSphereBounds(ForceInit);
}

int32 UCSGaussianComponent::GetCollisionTriangleCount() const
{
	return GeneratedCollisionTriangles;
}

bool UCSGaussianComponent::HasCollisionBody() const
{
	return CollisionMesh != nullptr && CollisionMesh->GetBodySetup() != nullptr;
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
