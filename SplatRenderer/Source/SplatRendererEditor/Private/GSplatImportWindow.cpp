#include "GSplatImportWindow.h"

#include "GSplatDialogHelpers.h"
#include "GSplatImporter.h"
#include "SPrimaryButton.h"
#include "Widgets/Input/SNumericEntryBox.h"
#include "Widgets/Layout/SUniformGridPanel.h"

#define LOCTEXT_NAMESPACE "GSplatImportWindow"


FText AxisToText(ECSGSplatSwizzleAxis Axis)
{
	switch (Axis)
	{
	case ECSGSplatSwizzleAxis::X:	 return INVTEXT("+X");
	case ECSGSplatSwizzleAxis::Y:	 return INVTEXT("+Y");
	case ECSGSplatSwizzleAxis::Z:	 return INVTEXT("+Z");
	case ECSGSplatSwizzleAxis::Xn: return INVTEXT("-X");
	case ECSGSplatSwizzleAxis::Yn: return INVTEXT("-Y");
	case ECSGSplatSwizzleAxis::Zn: return INVTEXT("-Z");
	default:
		checkNoEntry();
		break;
	}

	return INVTEXT("Invalid axis!");
}


void SGSplatSwizzleSelectionWidget::Construct(const FArguments& InArgs)
{
	SelectedAxis = InArgs._DefaultAxis;

	this->ChildSlot
	[
		SAssignNew(Container, SHorizontalBox)
	];

	// Generate buttons
	int32 NumAxes = static_cast<int32>(ECSGSplatSwizzleAxis::Max);
	SwizzleButtons.SetNum(NumAxes);
	for (int32 i = 0; i < NumAxes; i++)
	{
		ECSGSplatSwizzleAxis Axis = static_cast<ECSGSplatSwizzleAxis>(i);

		Container->AddSlot()
		[
			SAssignNew(SwizzleButtons[i], SButton)
			.Text(AxisToText(Axis))
			.ButtonStyle(FAppStyle::Get(), Axis == SelectedAxis ? TEXT("PrimaryButton") : TEXT("Button"))
			.OnClicked(this, &SGSplatSwizzleSelectionWidget::OnSwizzleClicked, Axis)
		];
	}
}

FReply SGSplatSwizzleSelectionWidget::OnSwizzleClicked(ECSGSplatSwizzleAxis Axis)
{
	SelectedAxis = Axis;
	RefreshStyles();

	return FReply::Handled();
}

void SGSplatSwizzleSelectionWidget::RefreshStyles()
{
	for (int32 i = 0; i < SwizzleButtons.Num(); i++)
	{
		ECSGSplatSwizzleAxis Axis = static_cast<ECSGSplatSwizzleAxis>(i);
		SwizzleButtons[i]->SetButtonStyle(
			&FAppStyle::Get().GetWidgetStyle<FButtonStyle>(Axis == SelectedAxis ? TEXT("PrimaryButton") : TEXT("Button"))
		);
	}
}


void SGSplatImportWindow::Construct(const FArguments& InArgs)
{
	ImportData = InArgs._ImportData;
	WidgetWindow = InArgs._WidgetWindow;

	ScaleFactor = ImportData->ScaleFactor;
	LccLod = ImportData->LccLod;
	SsprojIndex = ImportData->SsprojIndex;

	MetallicDefaultValue = ImportData->MetallicDefaultValue;
	RoughnessDefaultValue = ImportData->RoughnessDefaultValue;

	TSharedPtr<SBox> InspectorBox;
	this->ChildSlot
	[
		SNew(SBox)
		.MaxDesiredHeight(InArgs._MaxWindowHeight)
		.MaxDesiredWidth(InArgs._MaxWindowWidth)
		[
			SNew(SVerticalBox)
			+ AddInfoSlot(
				LOCTEXT("Import_CurrentFileTitle", "正在导入的文件："),
				FText(InArgs._FullPath)
			)
			+ AddInfoSlot(
				LOCTEXT("Import_CurrentSplatCount", "里面有多少个点："),
				FText::AsNumber(ImportData->NumSplats)
			)
			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(2)
			[
				SAssignNew(InspectorBox, SBox)
				.MaxDesiredHeight(650.0f)
				.WidthOverride(400.0f)
			]
			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(2)
			[
				SNew(SUniformGridPanel)
				.SlotPadding(2)
				+ SUniformGridPanel::Slot(1, 0)
				[
					SAssignNew(ImportButton, SPrimaryButton)
					.Text(LOCTEXT("GSplatImportWindow_Import", "导入"))
					.IsEnabled(this, &SGSplatImportWindow::CanImport)
					.OnClicked(this, &SGSplatImportWindow::OnImport)
				]
				+ SUniformGridPanel::Slot(2, 0)
				[
					SNew(SButton)
					.Text(LOCTEXT("GSplatImportWindow_Cancel", "取消"))
					.ToolTipText(LOCTEXT("GSplatImportWindow_Cancel_ToolTip", "不导入这个文件，直接关掉窗口。"))
					.OnClicked(this, &SGSplatImportWindow::OnCancel)
				]
			]
		]
	];

	InspectorBox->SetContent(
		SNew(SVerticalBox)
		+ AddOptionSlot(
			LOCTEXT("ImportNormalsCheckBoxLabel", "导入法线"),
			[this]
			{
				return SAssignNew(ImportNormalsCheckBox, SCheckBox)
				.ToolTipText(LOCTEXT("ImportNormalsCheckBoxTooltip", "法线 = 每个小面朝哪边。有它才能给模型打灯光。\n文件里没有的话这一项是灰的，不用管。"))
				.IsChecked(ImportData->bHasNormals ? ECheckBoxState::Checked : ECheckBoxState::Unchecked)
				.IsEnabled(ImportData->bHasNormals);
			}
		)
		+ AddOptionSlot(
			LOCTEXT("EstimateNormalsCheckBoxLabel", "自己猜法线（只有 SOG 文件能用）"),
			[this]
			{
				return SAssignNew(EstimateNormalsCheckBox, SCheckBox)
				.ToolTipText(LOCTEXT("EstimateNormalsCheckBoxTooltip",
					"SOG 文件存不了法线。打开这一项，程序会按每个点的形状猜一个法线出来，这样模型就能受灯光影响了。\n"
					"注意这是猜的，效果一般。想要最好的打光效果，用专门训练过「可打光」的模型（GS-IR）并从 PLY 导入。\n"
					"打开后，金属度和粗糙度会自动填上默认值。"))
				.IsChecked(ImportData->bEstimateNormals ? ECheckBoxState::Checked : ECheckBoxState::Unchecked)
				.IsEnabled(ImportData->bIsSog);
			}
		)
		+ AddOptionSlot(
			LOCTEXT("ImportHighOrderSHCheckBoxLabel", "导入高阶球谐"),
			[this]
			{
				return SAssignNew(ImportHighOrderSHCheckBox, SCheckBox)
				.ToolTipText(LOCTEXT("ImportHighOrderCheckBoxTooltip", "高阶球谐 = 让颜色随视角变化（类似反光、丝绸光泽）。\n没有它模型就是纯色的贴片。文件里没有的话这一项是灰的。"))
				.IsChecked(ImportData->bHasHighOrderSH ? ECheckBoxState::Checked : ECheckBoxState::Unchecked)
				.IsEnabled(ImportData->bHasHighOrderSH);
			}
		)
		+ AddOptionSlot(
			LOCTEXT("ImportMetallicRoughnessCheckBoxLabel", "导入金属度 / 粗糙度"),
			[this]
			{
				return SAssignNew(ImportMetallicRoughnessCheckBox, SCheckBox)
				.ToolTipText(LOCTEXT("ImportMetallicRoughnessCheckBoxTooltip", "有了金属度和粗糙度，模型才能反光、看起来像金属或塑料。\n文件里没有的话这一项是灰的。"))
				.IsChecked(ImportData->bHasMetallicRoughness ? ECheckBoxState::Checked : ECheckBoxState::Unchecked)
				.IsEnabled(ImportData->bHasMetallicRoughness);
			}
		)
		+ AddOptionSlot(
			LOCTEXT("PopMetallicRoughnessWithDefaultCheckBoxLabel", "文件里没有就用默认值"),
			[this]
			{
				return SAssignNew(PopulateMetallicRoughnessCheckBox, SCheckBox)
					.ToolTipText(LOCTEXT("PopMetallicRoughnessWithDefaultCheckBoxTooltip", "文件里没有金属度 / 粗糙度时，给每个点都填上下面那两个默认值。\n只有想让模型受灯光影响时才需要打开。"))
					.IsChecked(ImportData->bPopulateMRWithDefault ? ECheckBoxState::Checked : ECheckBoxState::Unchecked)
					.IsEnabled(!ImportData->bHasMetallicRoughness);
			}
		)
		+ AddOptionSlot(
			LOCTEXT("MetallicDefaultLabel", "默认金属度"),
			[this]
			{
				return SNew(SSpinBox<float>)
					.ToolTipText(LOCTEXT("MetallicDefaultTooltip", "0 = 完全不反光（像木头、布）；1 = 全是金属（像铁、镜子）。"))
					.Value_Lambda([this] { return MetallicDefaultValue; })
					.OnValueChanged_Lambda([this](float Val) { MetallicDefaultValue = Val; })
					.IsEnabled_Lambda([this](){ return PopulateMetallicRoughnessCheckBox->IsChecked(); });
			}
		)
		+ AddOptionSlot(
			LOCTEXT("RoughnessDefaultLabel", "默认粗糙度"),
			[this]
			{
				return SNew(SSpinBox<float>)
					.ToolTipText(LOCTEXT("RoughnessDefaultTooltip", "0 = 表面很光滑（高光集中）；1 = 表面很粗糙（高光散开）。"))
					.Value_Lambda([this] { return RoughnessDefaultValue; })
					.OnValueChanged_Lambda([this](float Val) { RoughnessDefaultValue = Val; })
					.IsEnabled_Lambda([this](){ return PopulateMetallicRoughnessCheckBox->IsChecked(); });
			}
		)
		+ AddOptionSlot(
			LOCTEXT("ScaleFactorLabel", "整体放大倍数"),
			[this]
			{
				return SNew(SSpinBox<float>)
				.ToolTipText(LOCTEXT("ScaleFactorTooltip", "导入后把模型放大多少倍。\n默认 100 是因为多数扫描文件用「米」，而虚幻用「厘米」，100 倍正好对上。\n如果模型导进来大得离谱或小得看不见，就改这个数。"))
				.Value_Lambda([this]{ return ScaleFactor; })
				.OnValueChanged_Lambda([this](float Val){ ScaleFactor = Val; });
			}
		)
		+ AddOptionSlot(
			LOCTEXT("LccLodLabel", "LCC 清晰度档位（-1 = 自动）"),
			[this]
			{
				return SNew(SSpinBox<int32>)
				.ToolTipText(LOCTEXT("LccLodTooltip",
					"只有 LCC / LCC2 格式才有这个选项，别的一律不用管。\n这类文件里存了好几个清晰度档位：0 是最糊的，数字越大越清晰。\n填 -1 = 让程序自己挑一个「点数不超预算的前提下最清晰」的档。"))
				.MinValue(-1)
				.MaxValue(16)
				.Value_Lambda([this] { return LccLod; })
				.OnValueChanged_Lambda([this](int32 Val) { LccLod = Val; });
			}
		)
		+ AddOptionSlot(
			LOCTEXT("SsprojIndexLabel", "要导入第几个模型"),
			[this]
			{
				return SNew(SSpinBox<int32>)
				.ToolTipText(LOCTEXT("SsprojIndexTooltip",
					"只有 SuperSplat 工程文件（.ssproj）才有这个选项。\n一个工程里可能存了好几个模型，这里填要导入第几个，从 0 开始数。"))
				.MinValue(0)
				.MaxValue(64)
				.Value_Lambda([this] { return SsprojIndex; })
				.OnValueChanged_Lambda([this](int32 Val) { SsprojIndex = Val; });
			}
		)
		+ AddOptionSlot(
			LOCTEXT("XAxisSwizzleLabel", "模型的左右方向"),
			[this]
			{
				return SAssignNew(XAxisSwizzleWidget, SGSplatSwizzleSelectionWidget)
				.DefaultAxis(ImportData->Swizzle[0]);
			}
		)
		+ AddOptionSlot(
			LOCTEXT("YAxisSwizzleLabel", "模型的前后方向"),
			[this]
			{
				return SAssignNew(YAxisSwizzleWidget, SGSplatSwizzleSelectionWidget)
				.DefaultAxis(ImportData->Swizzle[1]);
			}
		)
		+ AddOptionSlot(
			LOCTEXT("ZAxisSwizzleLabel", "模型的上下方向"),
			[this]
			{
				return SAssignNew(ZAxisSwizzleWidget, SGSplatSwizzleSelectionWidget)
				.DefaultAxis(ImportData->Swizzle[2]);
			}
		)
		+ AddOptionSlot(
			LOCTEXT("ConvertSHCheckBoxLabel", "颜色已经是普通 RGB"),
			[this]
			{
				return SAssignNew(BaseColorRGBCheckBox, SCheckBox)
				.ToolTipText(LOCTEXT("ConvertSHCheckBoxTooltip", "一般不用勾。\n只有当你的文件把颜色直接存成了 RGB（而不是球谐系数）时才勾，否则颜色会变得很奇怪。\n不确定就先别勾，导进来发现颜色不对再回来勾。"))
				.IsChecked(ImportData->bBaseColorIsRGB ? ECheckBoxState::Checked : ECheckBoxState::Unchecked);
			}
		)
		+ AddOptionSlot(
			LOCTEXT("ApplyGammaCorrectionCheckBoxLabel", "做伽马校正（调亮度）"),
			[this]
			{
				return SAssignNew(ApplyGammaCorrectionCheckBox, SCheckBox)
				.ToolTipText(LOCTEXT("ApplyGammaCorrectionCheckBoxTooltip", "导入时把颜色整体调亮或调暗一些。\n模型看起来发灰、发暗时勾上试试；正常情况不用勾。"))
				.IsChecked(ImportData->bApplyGammaCorrection ? ECheckBoxState::Checked : ECheckBoxState::Unchecked);
			}
		)
		+ AddOptionSlot(
			LOCTEXT("OpacityAsAlphaCheckBoxLabel", "把不透明度当作透明度"),
			[this]
			{
				return SAssignNew(OpacityAsAlphaCheckBox, SCheckBox)
				.ToolTipText(LOCTEXT("OpacityAsAlphaCheckBoxTooltip", "一般不用勾。\n只有当你的文件里「不透明度」那一列其实存的是别的含义（alpha）时才勾。\n不确定就别勾。"))
				.IsChecked(ImportData->bOpacityAsAlpha ? ECheckBoxState::Checked : ECheckBoxState::Unchecked);
			}
		)
	);
}

FReply SGSplatImportWindow::OnImport()
{
	bShouldImport = true;
	if (auto Window = WidgetWindow.Pin())
	{
		Window->RequestDestroyWindow();
	}
	return FReply::Handled();
}

FReply SGSplatImportWindow::OnCancel()
{
	bShouldImport = false;
	if (auto Window = WidgetWindow.Pin())
	{
		Window->RequestDestroyWindow();
	}
	return FReply::Handled();
}

bool SGSplatImportWindow::ShouldImport() const
{
	return bShouldImport;
}

bool SGSplatImportWindow::ShouldImportNormals() const
{
	return ImportNormalsCheckBox->IsChecked();
}

bool SGSplatImportWindow::ShouldEstimateNormals() const
{
	return EstimateNormalsCheckBox.IsValid() && EstimateNormalsCheckBox->IsChecked();
}

bool SGSplatImportWindow::ShouldImportHighOrderSH() const
{
	return ImportHighOrderSHCheckBox->IsChecked();
}

bool SGSplatImportWindow::ShouldImportMetallicRoughness() const
{
	return ImportMetallicRoughnessCheckBox->IsChecked();
}

bool SGSplatImportWindow::ShouldPopulateMetallicRoughnessWithDefault() const
{
	return PopulateMetallicRoughnessCheckBox->IsChecked();
}

bool SGSplatImportWindow::GetBaseColorIsRGB() const
{
	return BaseColorRGBCheckBox->IsChecked();
}

bool SGSplatImportWindow::GetApplyGammaCorrection() const
{
	return ApplyGammaCorrectionCheckBox->IsChecked();
}

bool SGSplatImportWindow::GetOpacityAsAlpha() const
{
	return OpacityAsAlphaCheckBox->IsChecked();
}

void SGSplatImportWindow::GetImportSwizzle(TArray<ECSGSplatSwizzleAxis>& Axes) const
{
	check(Axes.Num() == 3);
	Axes[0] = XAxisSwizzleWidget->GetSelectedAxis();
	Axes[1] = YAxisSwizzleWidget->GetSelectedAxis();
	Axes[2] = ZAxisSwizzleWidget->GetSelectedAxis();
}

bool SGSplatImportWindow::CanImport() const
{
	if (ScaleFactor == 0.0f)
	{
		return false;
	}

	// Check all swizzle axes are different
	TArray<ECSGSplatSwizzleAxis> Axes{ ECSGSplatSwizzleAxis::X, ECSGSplatSwizzleAxis::Y, ECSGSplatSwizzleAxis::Z };
	GetImportSwizzle(Axes);

	// Validate axes
	for (const auto& Axis : Axes)
	{
		switch (Axis)
		{
		case ECSGSplatSwizzleAxis::X:
		case ECSGSplatSwizzleAxis::Xn:
		case ECSGSplatSwizzleAxis::Y:
		case ECSGSplatSwizzleAxis::Yn:
		case ECSGSplatSwizzleAxis::Z:
		case ECSGSplatSwizzleAxis::Zn:
			break;
		default:
			return false;
		}
	}

	uint32 Counter = 0;
	for (const auto& i : Axes)
	for (const auto& j : Axes)
	{
		auto AbsAxis = [](ECSGSplatSwizzleAxis Axis)
		{
			switch (Axis)
			{
			case ECSGSplatSwizzleAxis::X:	 
			case ECSGSplatSwizzleAxis::Xn: return ECSGSplatSwizzleAxis::X;
			case ECSGSplatSwizzleAxis::Y:	 
			case ECSGSplatSwizzleAxis::Yn: return ECSGSplatSwizzleAxis::Y;
			case ECSGSplatSwizzleAxis::Z:	 
			case ECSGSplatSwizzleAxis::Zn: return ECSGSplatSwizzleAxis::Z;
			default:
				checkNoEntry();
			}
			return ECSGSplatSwizzleAxis::Max;
		};
		Counter += AbsAxis(i) == AbsAxis(j);
	}

	if (Counter != 3)
	{
		return false;
	}

	return true;
}

#undef LOCTEXT_NAMESPACE