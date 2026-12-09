#pragma once

#include "Modules/ModuleManager.h"

DECLARE_LOG_CATEGORY_EXTERN(LogSplatRendererCore, Log, All)


namespace Gaussians
{
	// Ability to force-disable all relighting via CVar (mostly for demonstration purposes)
	SPLATRENDERERCORE_API bool IsRelightingEnabled();
	SPLATRENDERERCORE_API bool IsRelightingEnabled_RenderThread();

	SPLATRENDERERCORE_API bool IsShadowsEnabled();
	SPLATRENDERERCORE_API bool IsShadowsEnabled_RenderThread();
}


class FSplatRendererCoreModule : public IModuleInterface
{
public:

	/** IModuleInterface implementation */
	virtual void StartupModule() override;
	virtual void ShutdownModule() override;
};
