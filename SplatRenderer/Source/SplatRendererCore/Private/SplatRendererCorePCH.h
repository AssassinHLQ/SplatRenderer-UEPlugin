// Copyright (c) 2026 Splat Renderer contributors.
// SPDX-License-Identifier: MIT
//
// Module PCH for SplatRendererCore.
//
// The renderer sources were originally written against UE 5.7, where the engine
// shared PCH happened to pull in a large slice of RHI / RenderCore / shader
// headers. UE 5.8 and 5.9 slimmed that down, so several private headers (for
// example GSDispatchHelper.h, which uses FRHIShaderResourceView in a signature)
// no longer see their dependencies.
//
// Listing them once here keeps the upstream sources untouched and keeps compile
// times down. UBT force-includes this header into every translation unit of the
// module (see PrivatePCHHeaderFile in SplatRendererCore.Build.cs).

#pragma once

#include "CoreMinimal.h"
#include "Engine/Engine.h"
#include "Engine/World.h"

// RHI
#include "RHI.h"
#include "RHIResources.h"
#include "RHIDefinitions.h"
#include "RHICommandList.h"
#include "RHIStaticStates.h"
#include "RenderingThread.h"

// Shaders
#include "Shader.h"
#include "ShaderCore.h"
#include "ShaderParameterStruct.h"
#include "ShaderParameterUtils.h"
#include "GlobalShader.h"
#include "VertexFactory.h"
#include "ShaderPermutation.h"

// Render graph
#include "RenderGraph.h"
#include "RenderGraphBuilder.h"
#include "RenderGraphResources.h"
#include "RenderGraphUtils.h"
#include "RenderGraphPass.h"

// Scene / view
#include "SceneView.h"
#include "SceneTypes.h"
#include "SceneTexturesConfig.h"
#include "RendererInterface.h"
#include "PrimitiveSceneProxy.h"
#include "SceneInterface.h"
#include "RendererModule.h"

// Misc
#include "RenderUtils.h"
#include "PixelFormat.h"
#include "Misc/Paths.h"
#include "Interfaces/IPluginManager.h"
