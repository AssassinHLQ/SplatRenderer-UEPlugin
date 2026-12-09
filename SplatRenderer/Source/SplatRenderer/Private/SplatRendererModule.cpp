// Copyright Epic Games, Inc. All Rights Reserved.

#include "SplatRendererModule.h"

#include "Interfaces/IPluginManager.h"
#include "GameplayTagsManager.h"

#define LOCTEXT_NAMESPACE "FSplatRendererModule"

DEFINE_LOG_CATEGORY(LogGSplats);


void FSplatRendererModule::StartupModule()
{
	FString PluginDir = IPluginManager::Get().FindPlugin(TEXT("SplatRenderer"))->GetBaseDir();

	FString PluginConfigDir = FPaths::Combine(PluginDir, TEXT("Config/Tags"));
	UGameplayTagsManager::Get().AddTagIniSearchPath(PluginConfigDir);
}

void FSplatRendererModule::ShutdownModule()
{
}

#undef LOCTEXT_NAMESPACE
	
IMPLEMENT_MODULE(FSplatRendererModule, SplatRenderer)