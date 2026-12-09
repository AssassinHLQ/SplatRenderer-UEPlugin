#pragma once

#include "CoreMinimal.h"
#include "Widgets/SCompoundWidget.h"

#include "CSGaussianSplatImportData.h"


class SGSplatSwizzleSelectionWidget : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SGSplatSwizzleSelectionWidget) {}
		SLATE_ARGUMENT(ECSGSplatSwizzleAxis, DefaultAxis)
	SLATE_END_ARGS()

public:
	void Construct(const FArguments& InArgs);

	inline ECSGSplatSwizzleAxis GetSelectedAxis() const { return SelectedAxis; }

private:
	FReply OnSwizzleClicked(ECSGSplatSwizzleAxis Axis);

	void RefreshStyles();

private:
	TSharedPtr<SHorizontalBox> Container;
	TArray<TSharedPtr<SButton>> SwizzleButtons;

	ECSGSplatSwizzleAxis SelectedAxis = ECSGSplatSwizzleAxis::X;
};


class SGSplatImportWindow : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SGSplatImportWindow) {}
		SLATE_ARGUMENT(UCSGaussianSplatImportData*, ImportData)

		SLATE_ARGUMENT(TSharedPtr<SWindow>, WidgetWindow)
		SLATE_ARGUMENT(FText, FullPath)
		SLATE_ARGUMENT(float, MaxWindowHeight)
		SLATE_ARGUMENT(float, MaxWindowWidth)
	SLATE_END_ARGS()

public:
	void Construct(const FArguments& InArgs);
	FReply OnImport();
	FReply OnCancel();
	bool ShouldImport() const;

	bool ShouldImportNormals() const;

	/** SOG only: estimate normals from splat shape so relighting can be enabled. */
	bool ShouldEstimateNormals() const;
	bool ShouldImportHighOrderSH() const;
	bool ShouldImportMetallicRoughness() const;

	bool ShouldPopulateMetallicRoughnessWithDefault() const;
	inline float GetDefaultMetallicValue() const { return MetallicDefaultValue; }
	inline float GetDefaultRoughnessValue() const { return RoughnessDefaultValue; }

	inline float GetScaleFactor() const { return ScaleFactor; }

	/** LCC / LCC2: -1 picks the level that fits the splat budget. */
	inline int32 GetLccLod() const { return LccLod; }

	/** SuperSplat project: which resource to import. */
	inline int32 GetSsprojIndex() const { return SsprojIndex; }

	bool GetBaseColorIsRGB() const;
	bool GetApplyGammaCorrection() const;
	bool GetOpacityAsAlpha() const;

	// Gets the swizzle to apply on import
	void GetImportSwizzle(TArray<ECSGSplatSwizzleAxis>& Axes) const;

private:

	bool CanImport() const;

private:
	UCSGaussianSplatImportData* ImportData = nullptr;

	TSharedPtr<SButton> ImportButton = nullptr;

	TSharedPtr<SCheckBox> ImportNormalsCheckBox = nullptr;
	TSharedPtr<SCheckBox> EstimateNormalsCheckBox = nullptr;
	TSharedPtr<SCheckBox> ImportHighOrderSHCheckBox = nullptr;
	TSharedPtr<SCheckBox> ImportMetallicRoughnessCheckBox = nullptr;
	TSharedPtr<SCheckBox> PopulateMetallicRoughnessCheckBox = nullptr;

	TSharedPtr<SCheckBox> BaseColorRGBCheckBox = nullptr;
	TSharedPtr<SCheckBox> ApplyGammaCorrectionCheckBox = nullptr;
	TSharedPtr<SCheckBox> OpacityAsAlphaCheckBox = nullptr;

	TSharedPtr<SGSplatSwizzleSelectionWidget> XAxisSwizzleWidget = nullptr;
	TSharedPtr<SGSplatSwizzleSelectionWidget> YAxisSwizzleWidget = nullptr;
	TSharedPtr<SGSplatSwizzleSelectionWidget> ZAxisSwizzleWidget = nullptr;

	TWeakPtr<SWindow> WidgetWindow = nullptr;

	float ScaleFactor = 0.0f;

	int32 LccLod = -1;
	int32 SsprojIndex = 0;

	float MetallicDefaultValue = 0.0f;
	float RoughnessDefaultValue = 0.0f;

	bool bShouldImport = false;
};
