#pragma once

#include "CoreMinimal.h"
#include "EditorFramework/AssetImportData.h"

#include "CSGaussianSplatImportData.generated.h"


UENUM()
enum class ECSGSplatSwizzleAxis : uint8
{
	X = 0,
	Y,
	Z,
	Xn,
	Yn,
	Zn,

	Max
};


/**
 * Cached with the GSplat asset so if it is reimported, the import settings can be recovered
 */
UCLASS()
class UCSGaussianSplatImportData : public UAssetImportData
{
	GENERATED_BODY()

public:

	// Number of splats found in the file
	UPROPERTY()
	int32 NumSplats = 0;

	// True when the source file was a SOG bundle (meta.json + lossless WebP images)
	UPROPERTY()
	bool bIsSog = false;

	// SOG container version (2 or 3), 0 for non-SOG sources
	UPROPERTY()
	int32 SogVersion = 0;

	// SOG has no normals, so relighting can only be enabled by estimating them
	// from the splat shapes. Off by default because it is an approximation.
	UPROPERTY()
	bool bEstimateNormals = false;

	// LCC / LCC2 bundles store several LOD levels. -1 picks the most detailed
	// level that stays within LccMaxSplats; 0 is the coarsest level.
	UPROPERTY()
	int32 LccLod = -1;

	UPROPERTY()
	int32 LccMaxSplats = 20000000;

	// Which resource/layer to take from a .ssproj project archive.
	UPROPERTY()
	int32 SsprojIndex = 0;

	// Optional property support
	UPROPERTY()
	bool bHasNormals = false;
	UPROPERTY()
	bool bHasHighOrderSH = false;
	UPROPERTY()
	bool bHasMetallicRoughness = false;

	UPROPERTY()
	bool bImportNormals = false;
	UPROPERTY()
	bool bImportHighOrderSH = false;
	UPROPERTY()
	bool bImportMetallicRoughness = false;

	UPROPERTY()
	bool bPopulateMRWithDefault = false;

	UPROPERTY()
	float MetallicDefaultValue = 0.0f;
	UPROPERTY()
	float RoughnessDefaultValue = 1.0f;

	// Transformation on import
	UPROPERTY()
	float ScaleFactor = 100.0f;

	// True if the base colour in the original PLY file is already in RGB (to know when to avoid transforming from SH representation to RGB)
	UPROPERTY()
	bool bBaseColorIsRGB = false;

	UPROPERTY()
	bool bApplyGammaCorrection = false;

	UPROPERTY()
	bool bOpacityAsAlpha = false;

	// Swizzling
	UPROPERTY()
	TArray<ECSGSplatSwizzleAxis> Swizzle{ ECSGSplatSwizzleAxis::Z, ECSGSplatSwizzleAxis::X, ECSGSplatSwizzleAxis::Yn };
};
