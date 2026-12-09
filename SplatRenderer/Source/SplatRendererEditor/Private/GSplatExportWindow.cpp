#include "GSplatExportWindow.h"

#include "GSplatDialogHelpers.h"
#include "SPrimaryButton.h"
#include "Widgets/Layout/SUniformGridPanel.h"

#define LOCTEXT_NAMESPACE "GSplatExportWindow"


// --- SGSplatOptionGroup ---

void SGSplatOptionGroup::Construct(const FArguments& InArgs)
{
	SelectedIndex = FMath::Clamp(InArgs._SelectedIndex, 0, FMath::Max(InArgs._Options.Num() - 1, 0));

	this->ChildSlot
	[
		SAssignNew(Container, SHorizontalBox)
	];

	// Generate buttons
	OptionButtons.SetNum(InArgs._Options.Num());
	for (int32 i = 0; i < OptionButtons.Num(); i++)
	{
		Container->AddSlot()
		[
			SAssignNew(OptionButtons[i], SButton)
			.Text(InArgs._Options[i])
			.ButtonStyle(FAppStyle::Get(), i == SelectedIndex ? TEXT("PrimaryButton") : TEXT("Button"))
			.OnClicked(this, &SGSplatOptionGroup::OnOptionClicked, i)
		];
	}

	RefreshStyles();
}

FReply SGSplatOptionGroup::OnOptionClicked(int32 Index)
{
	SelectedIndex = FMath::Clamp(Index, 0, FMath::Max(OptionButtons.Num() - 1, 0));
	RefreshStyles();

	if (OnOptionChanged)
	{
		OnOptionChanged(SelectedIndex);
	}

	return FReply::Handled();
}

void SGSplatOptionGroup::RefreshStyles()
{
	for (int32 i = 0; i < OptionButtons.Num(); i++)
	{
		OptionButtons[i]->SetButtonStyle(
			&FAppStyle::Get().GetWidgetStyle<FButtonStyle>(i == SelectedIndex ? TEXT("PrimaryButton") : TEXT("Button"))
		);
	}
}


// --- SGSplatExportWindow ---

void SGSplatExportWindow::Construct(const FArguments& InArgs)
{
	Asset = InArgs._Asset;
	WidgetWindow = InArgs._WidgetWindow;

	const FGaussianSplatData& Splats = Asset->Splats;

	const bool bHasImportData = Asset->AssetImportData != nullptr && Asset->AssetImportData	->Swizzle.Num() == 3;
	const bool bHasNormals = Splats.bHasNormals && Splats.Normals.Num() == Splats.SplatCount;
	const bool bHasHighOrderSH = Splats.bHasHighOrderSH && Splats.HighOrderHarmonicsCoefficients.Num() == Splats.SplatCount * FGaussianSplatData::NumHighOrderSH;
	const bool bHasMetallicRoughness = Splats.bHasMetallicRoughness && Splats.MetallicRoughness.Num() == Splats.SplatCount;

	const int32 DefaultSpaceIndex = bHasImportData ? 0 : 1;
		
	TSharedPtr<SBox> OptionsBox;
	this->ChildSlot
	[
		SNew(SBox)
		.MaxDesiredHeight(InArgs._MaxWindowHeight)
		.MaxDesiredWidth(InArgs._MaxWindowWidth)
		[
			SNew(SVerticalBox)
			+ AddInfoSlot(
				LOCTEXT("Export_AssetName", "要导出的模型："),
				FText::FromName(Asset->GetFName())
			)
			+ AddInfoSlot(
				LOCTEXT("Export_SplatCount", "里面有多少个点："),
				FText::AsNumber(Splats.SplatCount)
			)
			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(2)
			[
				SAssignNew(OptionsBox, SBox)
				.MaxDesiredHeight(650.0f)
			]
			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(2)
			[
				SNew(SUniformGridPanel)
				.SlotPadding(2)
				+ SUniformGridPanel::Slot(1, 0)
				[
					SAssignNew(ExportButton, SPrimaryButton)
					.Text(LOCTEXT("GSplatExportWindow_Export", "导出"))
					.OnClicked(this, &SGSplatExportWindow::OnExport)
				]
				+ SUniformGridPanel::Slot(2, 0)
				[
					SNew(SButton)
					.Text(LOCTEXT("GSplatExportWindow_Cancel", "取消"))
					.ToolTipText(LOCTEXT("GSplatExportWindow_Cancel_ToolTip", "不导出，直接关掉窗口。"))
					.OnClicked(this, &SGSplatExportWindow::OnCancel)
				]
			]
		]
	];

	OptionsBox->SetContent(
		SNew(SVerticalBox)
		+ AddOptionSlot(
			LOCTEXT("CoordinateSpaceLabel", "用哪套坐标"),
			[this, DefaultSpaceIndex, bHasImportData]
			{
				TSharedRef<SGSplatOptionGroup> Group = SAssignNew(CoordinateSpaceGroup, SGSplatOptionGroup)
				.Options({
					LOCTEXT("CoordinateSpaceOriginal", "原始（和扫描时一样）"),
					LOCTEXT("CoordinateSpaceUnreal", "虚幻（和场景里看到的一样）")
				})
				.SelectedIndex(DefaultSpaceIndex)
				.IsEnabled(bHasImportData);

				return Group;
			}
		)
		+ AddOptionSlot(
			LOCTEXT("HighOrderSHLabel", "带上高阶球谐"),
			[this, bHasHighOrderSH]
			{
				return SAssignNew(IncludeHighOrderSHCheckBox, SCheckBox)
				.ToolTipText(LOCTEXT("HighOrderSHTooltip", "把「颜色随视角变化」的数据也写进文件。\n带上文件会大很多；要在别的软件里继续用就打上。\n模型里没有的话这一项是灰的。"))
				.IsChecked(bHasHighOrderSH ? ECheckBoxState::Checked : ECheckBoxState::Unchecked)
				.IsEnabled(bHasHighOrderSH);
			}
		)
		+ AddOptionSlot(
			LOCTEXT("NormalsLabel", "带上法线"),
			[this, bHasNormals]
			{
				return SAssignNew(IncludeNormalsCheckBox, SCheckBox)
				.ToolTipText(LOCTEXT("NormalsTooltip", "把每个面朝哪边的信息写进文件。\n没有它，导出去的文件在别的软件里就不能打灯光。\n模型里没有的话这一项是灰的。"))
				.IsChecked(bHasNormals ? ECheckBoxState::Checked : ECheckBoxState::Unchecked)
				.IsEnabled(bHasNormals);
			}
		)
		+ AddOptionSlot(
			LOCTEXT("MetallicRoughnessLabel", "带上金属度 / 粗糙度"),
			[this, bHasMetallicRoughness]
			{
				return SAssignNew(IncludeMetallicRoughnessCheckBox, SCheckBox)
				.ToolTipText(LOCTEXT("MetallicRoughnessTooltip", "把反光相关的金属度和粗糙度写进文件。\n模型里没有的话这一项是灰的。"))
				.IsChecked(bHasMetallicRoughness ? ECheckBoxState::Checked : ECheckBoxState::Unchecked)
				.IsEnabled(bHasMetallicRoughness);
			}
		)
	);
}

FReply SGSplatExportWindow::OnExport()
{
	bShouldExport = true;
	if (auto Window = WidgetWindow.Pin())
	{
		Window->RequestDestroyWindow();
	}
	return FReply::Handled();
}

FReply SGSplatExportWindow::OnCancel()
{
	bShouldExport = false;
	if (auto Window = WidgetWindow.Pin())
	{
		Window->RequestDestroyWindow();
	}
	return FReply::Handled();
}

FGSplatExportOptions SGSplatExportWindow::GetExportOptions() const
{
	FGSplatExportOptions Options;

	Options.CoordinateSpace = (CoordinateSpaceGroup && CoordinateSpaceGroup->GetSelectedIndex() == 0)
		? EGSplatExportCoordinateSpace::OriginalCapture
		: EGSplatExportCoordinateSpace::UnrealEngine;

	Options.bIncludeHighOrderSH = IncludeHighOrderSHCheckBox.IsValid() && IncludeHighOrderSHCheckBox->IsChecked();

	Options.bIncludeNormals = IncludeNormalsCheckBox.IsValid() && IncludeNormalsCheckBox->IsChecked();

	Options.bIncludeMetallicRoughness = IncludeMetallicRoughnessCheckBox.IsValid() && IncludeMetallicRoughnessCheckBox->IsChecked();

	return Options;
}

#undef LOCTEXT_NAMESPACE
