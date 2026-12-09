#pragma once

#include "CoreMinimal.h"
#include "GameplayTagContainer.h"
#include "Components/PrimitiveComponent.h"

#include "CSGaussianSplatAsset.h"

#include "CSGaussianComponent.generated.h"


/** 补洞方式：算碰撞时要不要把模型的缝隙堵上。 */
UENUM()
enum class ECSGSplatCollisionFill : uint8
{
	/** 不补。适合模型本来就是封死的东西（比如一个箱子、一辆车）。 */
	None UMETA(DisplayName = "不补（模型本来就是实心的）"),
	/** 从外面往里封口。适合室内扫描、房间，人能在里面走。 */
	External UMETA(DisplayName = "从外面封口（室内扫描、房间）"),
	/** 每一列从地面往上填到最低的表面。适合室外扫描、地形、马路。 */
	Floor UMETA(DisplayName = "把地面填实（室外扫描、地形）"),
};


/** 碰撞生成的设置。参数含义和 splat-transform 的一样。 */
USTRUCT()
struct FSGSCollisionSettings
{
	GENERATED_BODY()

	/** 把场景切成小方块来算碰撞，这个数就是小方块的边长（厘米）。
	 *  越小越精细，但也越慢、越占内存。
	 *  建议：室内 5，室外大场景 10~30。 */
	UPROPERTY(EditAnywhere, Category = "碰撞", meta = (ClampMin = "0.5", DisplayName = "格子大小（厘米）"))
	float VoxelSize = 5.0f;

	/** 比这个更透明的点直接当不存在。
	 *  调大 = 碰撞更薄（薄薄的墙皮会被漏掉）；调小 = 碰撞更厚（会把雾也算进去）。
	 *  不确定就保持 0.1。 */
	UPROPERTY(EditAnywhere, Category = "碰撞", meta = (ClampMin = "0", ClampMax = "1", DisplayName = "多淡的算没东西"))
	float OpacityThreshold = 0.1f;

	/** 补洞方式。不确定选哪个？室内扫描选「从外面封口」，航拍地形选「把地面填实」。 */
	UPROPERTY(EditAnywhere, Category = "碰撞", meta = (DisplayName = "补洞方式"))
	ECSGSplatCollisionFill FillMode = ECSGSplatCollisionFill::None;

	/** 补洞时，多宽的缝算「该堵上」（厘米）。
	 *  太大 = 门窗、通道被堵死；太小 = 扫描的破洞补不上。 */
	UPROPERTY(EditAnywhere, Category = "碰撞", meta = (ClampMin = "0", DisplayName = "多大的缝要堵上（厘米）"))
	float FillSize = 160.0f;

	/** 在模型里掏一个能让人走进去的空间。
	 *  开了之后要填下面的「洞多高」「洞多粗」「从哪开始掏」。 */
	UPROPERTY(EditAnywhere, Category = "碰撞", meta = (DisplayName = "掏一个能走路的洞"))
	bool bCarve = false;

	/** 掏出来的洞有多高（厘米）。人的身高大约 170。 */
	UPROPERTY(EditAnywhere, Category = "碰撞", meta = (ClampMin = "0", EditCondition = "bCarve", DisplayName = "洞多高（厘米）"))
	float CarveHeight = 160.0f;

	/** 掏出来的洞有多粗（厘米）。人的肩宽大约 50。 */
	UPROPERTY(EditAnywhere, Category = "碰撞", meta = (ClampMin = "0", EditCondition = "bCarve", DisplayName = "洞多粗（厘米）"))
	float CarveRadius = 20.0f;

	/** 从哪个位置开始掏（世界坐标）。填一个你确定在模型里面的点。 */
	UPROPERTY(EditAnywhere, Category = "碰撞", meta = (EditCondition = "bCarve", DisplayName = "从哪开始掏（位置）"))
	FVector Seed = FVector::ZeroVector;

	/** 把生成的碰撞表面磨圆几次，避免坑坑洼洼。
	 *  0 = 原样；2 够用；太大会把细节抹平。 */
	UPROPERTY(EditAnywhere, Category = "碰撞", meta = (ClampMin = "0", ClampMax = "8", DisplayName = "把表面磨圆几次"))
	int32 SmoothIterations = 2;
};


UCLASS(Blueprintable, ClassGroup = (Rendering), hidecategories = (Collision, Physics, Navigation), meta=(BlueprintSpawnableComponent, DisplayName = "泼溅模型"))
class SPLATRENDERER_API UCSGaussianComponent : public UPrimitiveComponent
{
	GENERATED_BODY()
public:

	//  TOD O: Need custom setter to make it BP-RW
	/** 要显示的模型。把内容浏览器里的泼溅资产拖进来就行。 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="泼溅模型", meta = (DisplayName = "要显示的模型"))
	TObjectPtr<UCSGaussianSplatAsset> GaussianSplatAsset = nullptr;


	/** 整体放大或缩小。1 = 原始大小。 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="泼溅模型", meta = (DisplayName = "整体放大倍数"))
	float SplatScaleMultiplier = 1.0f;

	/** 模型往地上投影时用的材质。不懂就别动。 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "泼溅模型", AdvancedDisplay, meta = (DisplayName = "投影用的材质"))
	UMaterialInterface* ShadowMaterial;

	/** 只有带这些标签的裁剪框才会影响这个模型。留空 = 所有裁剪框都管它。 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "泼溅模型|裁剪", DisplayName="只受这些标签的裁剪框影响")
	FGameplayTagContainer ClippingTags;

	/** 关掉 = 标签沾边就算；打开 = 标签必须一模一样才算。 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "泼溅模型|裁剪", DisplayName="标签必须一模一样")
	bool bClippingTagsExactMatchOnly = false;

	/** 碰撞怎么生成。改完点下面的「生成碰撞」才会生效。 */
	UPROPERTY(EditAnywhere, Category = "泼溅模型|碰撞", meta = (DisplayName = "碰撞设置"))
	FSGSCollisionSettings CollisionSettings;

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

	/** 把裁剪框裁剩下的部分另存成一个新模型。 */
	UFUNCTION(Category="泼溅模型", CallInEditor, DisplayName="导出裁剪后的模型")
	void ExportClippedSplat();

	/** 按上面的碰撞设置生成碰撞体。生成后角色就能站在模型上、撞到墙。 */
	UFUNCTION(Category = "泼溅模型|碰撞", CallInEditor, BlueprintCallable, DisplayName = "生成碰撞")
	void GenerateCollision();

	/** 删掉生成好的碰撞体。 */
	UFUNCTION(Category = "泼溅模型|碰撞", CallInEditor, BlueprintCallable, DisplayName = "删掉碰撞")
	void ClearCollision();

	/** 碰撞体有多少个三角面。没生成过就是 0。 */
	UFUNCTION(Category = "泼溅模型|碰撞", BlueprintPure, DisplayName = "碰撞体有多少面")
	int32 GetCollisionTriangleCount() const;

	/** 碰撞体是否真的挂上了物理。 */
	UFUNCTION(Category = "泼溅模型|碰撞", BlueprintPure, DisplayName = "碰撞体能用吗")
	bool HasCollisionBody() const;

	/** 碰撞体的范围（世界坐标）。没生成过就是空的。 */
	UFUNCTION(Category = "泼溅模型|碰撞", BlueprintPure, DisplayName = "碰撞体的范围")
	FBoxSphereBounds GetCollisionBounds() const { return CollisionBounds; }

private:
	UFUNCTION()
	void OnAssetUpdated();

private:
	TWeakObjectPtr<UCSGaussianSplatAsset> PrevGaussianSplatAsset = nullptr;

	UPROPERTY(Transient)
	TObjectPtr<class UProceduralMeshComponent> CollisionMesh = nullptr;

	UPROPERTY(Transient)
	int32 GeneratedCollisionTriangles = 0;

	UPROPERTY(Transient)
	FBoxSphereBounds CollisionBounds;

#if WITH_EDITORONLY_DATA
	UPROPERTY()
	UTexture2D* SpriteTexture;
#endif
};


UCLASS(Blueprintable, meta = (DisplayName = "泼溅模型"))
class SPLATRENDERER_API ACSGaussianActor : public AActor
{
	GENERATED_UCLASS_BODY()

public:
	UPROPERTY(BlueprintReadOnly, VisibleAnywhere, Category = "泼溅模型", meta=(AllowPrivateAccess=true, DisplayName = "泼溅模型组件"))
	TObjectPtr<UCSGaussianComponent> GaussianSplatComponent;
};
