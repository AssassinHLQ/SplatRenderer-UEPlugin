#include "GSplatFactory.h"

#if WITH_EDITOR

#include <happly.h>

#include "SplatRendererEditorModule.h"
#include "CSGaussianSplatAsset.h"
#include "CSGaussianSplatImportData.h"
#include "GSplatImporter.h"
#include "GSplatImportWindow.h"
#include "EditorFramework/AssetImportData.h"
#include "Interfaces/IMainFrameModule.h"
#include "HAL/PlatformApplicationMisc.h"

#define LOCTEXT_NAMESPACE "GSplatFactory"


static bool ShowGSplatImportWindow(const FString& Filename, UCSGaussianSplatImportData* ImportData)
{
	check(ImportData);

	TSharedPtr<SWindow> ParentWindow;

	if (FModuleManager::Get().IsModuleLoaded("MainFrame"))
	{
		IMainFrameModule& MainFrame = FModuleManager::LoadModuleChecked<IMainFrameModule>("MainFrame");
		ParentWindow = MainFrame.GetParentWindow();
	}

	// Compute centered window position based on max window size, which include when all categories are expanded
	constexpr float ImportWindowWidth = 550.0f;
	constexpr float ImportWindowHeight = 800.0f;
	FVector2D ImportWindowSize = FVector2D(ImportWindowWidth, ImportWindowHeight); // Max window size it can get based on current slate

	FSlateRect WorkAreaRect = FSlateApplicationBase::Get().GetPreferredWorkArea();
	FVector2D DisplayTopLeft(WorkAreaRect.Left, WorkAreaRect.Top);
	FVector2D DisplaySize(WorkAreaRect.Right - WorkAreaRect.Left, WorkAreaRect.Bottom - WorkAreaRect.Top);

	float ScaleFactor = FPlatformApplicationMisc::GetDPIScaleFactorAtPoint(DisplayTopLeft.X, DisplayTopLeft.Y);
	ImportWindowSize *= ScaleFactor;

	FVector2D WindowPosition = (DisplayTopLeft + (DisplaySize - ImportWindowSize) / 2.0f) / ScaleFactor;

	TSharedRef<SWindow> Window = SNew(SWindow)
		.Title(NSLOCTEXT("UnrealEd", "GSplatImportOptionsTitle", "Gaussian Splat Import Options"))
		.SizingRule(ESizingRule::Autosized)
		.AutoCenter(EAutoCenter::None)
		.ClientSize(ImportWindowSize)
		.ScreenPosition(WindowPosition);

	TSharedPtr<SGSplatImportWindow> GSplatOptionWindow;
	Window->SetContent
	(
		SAssignNew(GSplatOptionWindow, SGSplatImportWindow)
		.ImportData(ImportData)
		.WidgetWindow(Window)
		.FullPath(FText::FromString(Filename))
		.MaxWindowHeight(ImportWindowHeight)
		.MaxWindowWidth(ImportWindowWidth)
	);

	FSlateApplication::Get().AddModalWindow(Window, ParentWindow, false);

	ImportData->bImportNormals = GSplatOptionWindow->ShouldImportNormals();
	ImportData->bImportHighOrderSH = GSplatOptionWindow->ShouldImportHighOrderSH();
	ImportData->bImportMetallicRoughness = GSplatOptionWindow->ShouldImportMetallicRoughness();

	ImportData->bEstimateNormals = GSplatOptionWindow->ShouldEstimateNormals();

	ImportData->bPopulateMRWithDefault = GSplatOptionWindow->ShouldPopulateMetallicRoughnessWithDefault();
	ImportData->MetallicDefaultValue = GSplatOptionWindow->GetDefaultMetallicValue();
	ImportData->RoughnessDefaultValue = GSplatOptionWindow->GetDefaultRoughnessValue();

	ImportData->ScaleFactor = GSplatOptionWindow->GetScaleFactor();
	ImportData->LccLod = GSplatOptionWindow->GetLccLod();
	ImportData->SsprojIndex = GSplatOptionWindow->GetSsprojIndex();

	GSplatOptionWindow->GetImportSwizzle(ImportData->Swizzle);

	ImportData->bBaseColorIsRGB = GSplatOptionWindow->GetBaseColorIsRGB();
	ImportData->bApplyGammaCorrection = GSplatOptionWindow->GetApplyGammaCorrection();
	ImportData->bOpacityAsAlpha = GSplatOptionWindow->GetOpacityAsAlpha();

	return GSplatOptionWindow->ShouldImport();
}


UGSplatFactory::UGSplatFactory()
{
	SupportedClass = UCSGaussianSplatAsset::StaticClass();
	bCreateNew = true;
	bEditorImport = true;

	Formats.Add(TEXT("ply;Gaussian Splat (PLY)"));
	Formats.Add(TEXT("sog;Gaussian Splat (SOG bundle)"));
	Formats.Add(TEXT("spz;Gaussian Splat (Niantic SPZ)"));
	Formats.Add(TEXT("ksplat;Gaussian Splat (KSPLAT)"));
	Formats.Add(TEXT("lcc;Gaussian Splat (LCC bundle)"));
	Formats.Add(TEXT("lcc2;Gaussian Splat (LCC2 bundle)"));
	Formats.Add(TEXT("ssproj;Gaussian Splat (SuperSplat project)"));
}

bool UGSplatFactory::ShouldShowInNewMenu() const
{
	return false;
}

FText UGSplatFactory::GetDisplayName() const
{
	return LOCTEXT("GSplatFactoryDescription", "Gaussian Splat");
}

bool UGSplatFactory::CanCreateNew() const
{
	return false;
}

UObject* UGSplatFactory::FactoryCreateNew(UClass* InClass, UObject* InParent, FName InName, EObjectFlags Flags,
                                          UObject* Context, FFeedbackContext* Warn)
{
	UCSGaussianSplatAsset* Object = NewObject<UCSGaussianSplatAsset>(InParent, InClass, InName, Flags);
	return Object;
}

bool UGSplatFactory::FactoryCanImport(const FString& Filename)
{
	return GSplatImporter::IsSupportedFormat(Filename);
}

bool UGSplatFactory::DoesSupportClass(UClass* Class)
{
	return Class == UCSGaussianSplatAsset::StaticClass();
}

UClass* UGSplatFactory::ResolveSupportedClass()
{
	return UCSGaussianSplatAsset::StaticClass();
}

UObject* UGSplatFactory::FactoryCreateFile(UClass* InClass, UObject* InParent, FName InName, EObjectFlags Flags,
	const FString& Filename, const TCHAR* Parms, FFeedbackContext* Warn, bool& bOutOperationCanceled)
{
	return ImportInternal(InClass, InParent, InName, Flags, Filename, Parms, bOutOperationCanceled, false);
}

bool UGSplatFactory::CanReimport(UObject* Obj, TArray<FString>& OutFilenames)
{
	UCSGaussianSplatAsset* pGS = Cast<UCSGaussianSplatAsset>(Obj);
	if (pGS && pGS->AssetImportData)
	{
		pGS->AssetImportData->ExtractFilenames(OutFilenames);
		return true;
	}
	return false;
}

void UGSplatFactory::SetReimportPaths(UObject* Obj, const TArray<FString>& NewReimportPaths)
{
	UCSGaussianSplatAsset* pGS = Cast<UCSGaussianSplatAsset>(Obj);
	if (pGS && ensure(NewReimportPaths.Num() == 1))
	{
		pGS->AssetImportData->UpdateFilenameOnly(NewReimportPaths[0]);
	}
}

EReimportResult::Type UGSplatFactory::Reimport(UObject* Obj)
{
	if (!Obj || !Obj->IsA(UCSGaussianSplatAsset::StaticClass()))
	{
		return EReimportResult::Failed;
	}
	UCSGaussianSplatAsset* pGS = Cast<UCSGaussianSplatAsset>(Obj);

	const FString Filename = pGS->AssetImportData->GetFirstFilename();
	if (!Filename.Len() || IFileManager::Get().FileSize(*Filename) == INDEX_NONE || !FactoryCanImport(Filename))
	{
		UE_LOG(LogGSplatEditor, Error, TEXT("Reimport failed! Filename '%s' is invalid or no such file exists."), *Filename);
		return EReimportResult::Failed;
	}

	bool bOutCanceled = false;
	if (!ImportInternal(pGS->GetClass(), pGS->GetOuter(), *pGS->GetName(), RF_Public | RF_Standalone, Filename, nullptr, bOutCanceled, true, pGS))
	{
		return bOutCanceled ? EReimportResult::Cancelled : EReimportResult::Failed;
	};

	pGS->DetachResource();
	pGS->OnAssetUpdate.Broadcast();
	(void)pGS->MarkPackageDirty();

	return EReimportResult::Succeeded;
}

UObject* UGSplatFactory::ImportInternal(UClass* InClass, UObject* InParent, FName InName, EObjectFlags Flags,
	const FString& Filename, const TCHAR* Parms, bool& bOutOperationCanceled, bool bIsReimport, UCSGaussianSplatAsset* InExistingAsset)
{
	GEditor->GetEditorSubsystem<UImportSubsystem>()->BroadcastAssetPreImport(this, InClass, InParent, InName, Parms);

	UCSGaussianSplatAsset* Object = InExistingAsset ? InExistingAsset : NewObject<UCSGaussianSplatAsset>(InParent, InClass, InName, Flags);
	if (!Object->AssetImportData)
	{
		Object->AssetImportData = NewObject<UCSGaussianSplatImportData>(InParent, UCSGaussianSplatImportData::StaticClass());
	}
	

	bOutOperationCanceled = false;
	const bool bIsUnattended = (IsAutomatedImport() || FApp::IsUnattended()
							 || IsRunningCommandlet() || GIsRunningUnattendedScript);

	if (Filename.IsEmpty())
	{
		return nullptr;
	}

	const GSplatImporter::EFormat Format = GSplatImporter::DetectFormat(Filename);
	const bool bIsSog = Format == GSplatImporter::EFormat::Sog;
	const bool bHasNoNormals = bIsSog
		|| Format == GSplatImporter::EFormat::Spz
		|| Format == GSplatImporter::EFormat::Ksplat
		|| Format == GSplatImporter::EFormat::Lcc;

	// Parse file into preview data required for import dialogue
	happly::PLYData* PlyData = nullptr;
	ON_SCOPE_EXIT
	{
		if (PlyData)
		{
			delete PlyData;
		}
	};

	const bool bParsed = GSplatImporter::ParseAny(Filename, *Object->AssetImportData, &PlyData);

	if (!bParsed)
	{
		UE_LOG(LogGSplatEditor, Error, TEXT("Failed to parse splat file: %s"), *Filename);

		FMessageDialog::Open(EAppMsgType::Ok,
			LOCTEXT("ImportFailedDialogText", "Failed to parse the splat file. See output log for details."),
			LOCTEXT("ImportFailedDialogTitle", "Splat Parse Failed")
		);
	}

	// Open import dialogue for user to select options
	if (!bIsUnattended)
	{
		if (!ShowGSplatImportWindow(Filename, Object->AssetImportData))
		{
			bOutOperationCanceled = true;

			if (bIsReimport)
			{
				return Object;
			}

			return nullptr;
		}
	}

	//Object could be existing object, only proceed with emptying when made sure we are reloading data
	Object->Splats.Empty();

	// Estimating normals is only useful when the splat can actually be relit,
	// which also requires metallic/roughness to be present.
	if (bHasNoNormals && Object->AssetImportData->bEstimateNormals)
	{
		Object->AssetImportData->bPopulateMRWithDefault = true;
	}

	// Proceed with import, applying specified options during import
	const bool bImported = GSplatImporter::ImportAny(*Object->AssetImportData, Filename, PlyData, Object->Splats);

	if (!bImported)
	{
		UE_LOG(LogGSplatEditor, Error, TEXT("Failed to import splat: %s"), *Filename);
		Object->Splats.Empty();

		FMessageDialog::Open(EAppMsgType::Ok,
			LOCTEXT("ImportFailedDialogText", "Failed to import the splat file. See output log for details."),
			LOCTEXT("ImportFailedDialogTitle", "Splat Import Failed")
		);

		return nullptr;
	}

	Object->AssetImportData->Update(Filename);
	GEditor->GetEditorSubsystem<UImportSubsystem>()->BroadcastAssetPostImport(this, Object);

	return Object;
}

#undef LOCTEXT_NAMESPACE

#endif // WITH_EDITOR