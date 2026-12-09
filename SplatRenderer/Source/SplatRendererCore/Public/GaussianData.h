#pragma once

#include "CoreMinimal.h"

#include "GaussianData.generated.h"


/**
 * 一个泼溅模型里所有点的数据。
 * 每个点就是一个「小纸片」：有位置、朝向、大小、颜色和透明度。
 */
USTRUCT()
struct SPLATRENDERERCORE_API FGaussianSplatData
{
	GENERATED_BODY()

	/** 这个模型一共有多少个点。 */
	UPROPERTY(Category="模型数据", VisibleAnywhere, meta = (DisplayName = "点的数量"))
	uint32 SplatCount = 0;

	// Required properties:

	// Splat position (x, y, z)
	UPROPERTY()
	TArray<FVector3f> Positions;

	// Splat orientation coming as wxyz from PLY (rot_0, rot_1, rot_2, rot_3)
	UPROPERTY()
	TArray<FQuat4f> Orientations;

	// Splat scale (scale_0, scale_1, scale_2)
	UPROPERTY()
	TArray<FVector3f> Scales;

	// Spherical Harmonics coefficients - Zero order (f_dc_0, f_dc_1, f_dc_2)
	// TODO: We now convert from SH representation to RGB on import. This field should be renamed to reflect that
	UPROPERTY()
	TArray<FVector4f> ZeroOrderHarmonicsCoefficientsAndOpacities;


	// Optional properties:

	/** 文件里有没有「法线」（每个面朝哪边）。有法线才能打灯光。 */
	UPROPERTY(Category="模型数据", VisibleAnywhere, meta = (DisplayName = "文件里有法线吗"))
	bool bHasNormals = false;

	/** 有法线的时候，用不用它来打灯光。关掉 = 模型回到「自带颜色、不受灯光影响」。 */
	UPROPERTY(Category="模型数据", EditAnywhere, meta=(EditCondition="bHasNormals", DisplayName="用法线打灯光", ToolTip="有法线的时候，用不用它来打灯光。关掉后模型回到「自带颜色、不受灯光影响」的样子。"))
	bool bUseNormals = true;

	/** 文件里有没有「高阶球谐」。它让颜色会随视角变化（类似反光）。 */
	UPROPERTY(Category="模型数据", VisibleAnywhere, meta = (DisplayName = "文件里有高阶球谐吗"))
	bool bHasHighOrderSH = false;

	/** 有高阶球谐的时候，用不用它。关掉能省显存。 */
	UPROPERTY(Category="模型数据", EditAnywhere, meta = (EditCondition = "bHasNormals", DisplayName="用高阶球谐", ToolTip = "有高阶球谐的时候，用不用它。关掉能省显存，但颜色不会随视角变化。"))
	bool bUseHighOrderSH = true;

	/** 文件里有没有「金属度 / 粗糙度」。有它才能做出金属反光的效果。 */
	UPROPERTY(Category="模型数据", VisibleAnywhere, meta = (DisplayName = "文件里有金属度/粗糙度吗"))
	bool bHasMetallicRoughness = false;

	/** 有金属度 / 粗糙度的时候，用不用它。关掉 = 当成普通的哑光表面。 */
	UPROPERTY(Category="模型数据", EditAnywhere, meta = (EditCondition = "bHasNormals", DisplayName="用金属度/粗糙度", ToolTip = "有金属度/粗糙度的时候，用不用它。关掉后当成普通的哑光表面。"))
	bool bUseMetallicRoughness = true;

	bool UseNormals() const { return bHasNormals && bUseNormals; }
	bool UseHighOrderSH() const { return bHasHighOrderSH && bUseHighOrderSH; }
	bool UseMetallicRoughness() const { return bHasMetallicRoughness && bUseMetallicRoughness; }

	// Normal vectors [optional] (nx, ny, nz)
	UPROPERTY()
	TArray<FVector3f> Normals;

	// Spherical Harmonics coefficients [optional] - High order (f_rest_0, ..., f_rest_44)
	UPROPERTY()
	TArray<float> HighOrderHarmonicsCoefficients;

	// PBR properties (metallic, roughness)
	UPROPERTY()
	TArray<FVector2f> MetallicRoughness;


protected:
	// Bounds of all splats in the model. Used for hit proxies, wireframes, culling
	/** 模型有多大。用来判断「这个模型在不在镜头里」。 */
	UPROPERTY(Category="模型数据", VisibleAnywhere, meta = (IgnoreForMemberInitializationTest, DisplayName = "模型的范围"))
	FBoxSphereBounds Bounds;


public:

	bool SupportsRelighting() const
	{
		return UseNormals() && UseMetallicRoughness();
	}

public:
	FGaussianSplatData()
	{
		Resize(SplatCount);
	}
	
	FGaussianSplatData(uint32 Num)
	{
		Resize(Num);
	}

	void CopyFrom(const FGaussianSplatData* Other);

	void Empty();
	void Resize(uint32 Num);

	void RecalculateBounds();
	const FBoxSphereBounds& GetBounds() const { return Bounds; }

	static constexpr uint32 NumHighOrderSH = 45;
};
