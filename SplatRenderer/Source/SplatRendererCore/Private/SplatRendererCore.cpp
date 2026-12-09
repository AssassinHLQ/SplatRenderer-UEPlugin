#include "SplatRendererCore.h"
#include "Interfaces/IPluginManager.h"

#define LOCTEXT_NAMESPACE "FSplatRendererCoreModule"

DEFINE_LOG_CATEGORY(LogSplatRendererCore);


static TAutoConsoleVariable<bool> CVarGaussiansRelighting(
	TEXT("r.Gaussians.Relighting"),
	true,
	TEXT("Global toggle for Gaussian relighting."),
	ECVF_RenderThreadSafe
);

static TAutoConsoleVariable<bool> CVarGaussiansShadows(
	TEXT("r.Gaussians.Shadows"),
	true,
	TEXT("Global toggle for Gaussian shadow casting."),
	ECVF_RenderThreadSafe
);


namespace Gaussians
{

	bool IsRelightingEnabled()
	{
		return CVarGaussiansRelighting.GetValueOnAnyThread();
	}

	bool IsRelightingEnabled_RenderThread()
	{
		return CVarGaussiansRelighting.GetValueOnRenderThread();
	}

	bool IsShadowsEnabled()
	{
		return CVarGaussiansShadows.GetValueOnAnyThread();
	}

	bool IsShadowsEnabled_RenderThread()
	{
		return CVarGaussiansShadows.GetValueOnRenderThread();
	}

}

void FSplatRendererCoreModule::StartupModule()
{
	FString PluginDir = IPluginManager::Get().FindPlugin(TEXT("SplatRenderer"))->GetBaseDir();

	FString PluginShaderDir = FPaths::Combine(PluginDir, TEXT("Shaders"));
	AddShaderSourceDirectoryMapping(TEXT("/Plugin/SplatRenderer"), PluginShaderDir);
	AddShaderSourceSharedVirtualDirectory(TEXT("/Plugin/SplatRenderer/Shared/"));
}

void FSplatRendererCoreModule::ShutdownModule()
{
}

#undef LOCTEXT_NAMESPACE
	
IMPLEMENT_MODULE(FSplatRendererCoreModule, SplatRendererCore)