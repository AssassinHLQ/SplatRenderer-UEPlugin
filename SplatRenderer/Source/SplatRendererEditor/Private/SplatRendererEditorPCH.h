// Copyright (c) 2026 Splat Renderer contributors.
// SPDX-License-Identifier: MIT
//
// Module PCH for the SplatRendererEditor module. Same rationale as the other
// modules: UE 5.8/5.9 no longer leak editor headers through the shared PCH.

#pragma once

#include "CoreMinimal.h"

// Engine / editor core
#include "Engine/Engine.h"
#include "Editor.h"
#include "UnrealEdGlobals.h"
#include "Editor/UnrealEdEngine.h"
#include "Editor/EditorEngine.h"
#include "Misc/MessageDialog.h"
#include "Misc/ScopedSlowTask.h"
#include "Misc/Paths.h"
#include "Misc/PackageName.h"
#include "Misc/App.h"
#include "HAL/PlatformFileManager.h"
#include "HAL/FileManager.h"
#include "FileHelpers.h"

// Asset pipeline
#include "AssetToolsModule.h"
#include "IAssetTools.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "ContentBrowserModule.h"
#include "IContentBrowserSingleton.h"
#include "Factories/Factory.h"
#include "EditorFramework/AssetImportData.h"
#include "Subsystems/ImportSubsystem.h"
#include "EditorSubsystem.h"

// Slate / UI
#include "Framework/Application/SlateApplication.h"
#include "Widgets/SCompoundWidget.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Input/SCheckBox.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Text/STextBlock.h"
#include "Widgets/Layout/SBox.h"
#include "Styling/AppStyle.h"
#include "Interfaces/IMainFrameModule.h"

// Json
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

// Asset type actions / brokers / factories
#include "AssetTypeActions_Base.h"
#include "ComponentAssetBroker.h"
#include "ActorFactories/ActorFactory.h"
#include "ToolMenus.h"
#include "Modules/ModuleManager.h"

// Slate widgets used by the import / export dialogs
#include "SPrimaryButton.h"
#include "Widgets/Input/SNumericEntryBox.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Input/SComboBox.h"
#include "Widgets/Layout/SUniformGridPanel.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SSeparator.h"
#include "Widgets/Text/SRichTextBlock.h"
#include "Widgets/Images/SImage.h"
#include "Styling/CoreStyle.h"
#include "Framework/Docking/TabManager.h"
#include "Widgets/Docking/SDockTab.h"

// Dialogs / progress
#include "Widgets/Notifications/SNotificationList.h"
#include "Framework/Notifications/NotificationManager.h"
