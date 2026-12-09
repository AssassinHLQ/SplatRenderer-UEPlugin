// Copyright (c) 2026 Splat Renderer contributors.
// SPDX-License-Identifier: MIT
//
// Module PCH for the SplatRenderer runtime module.
//
// UE 5.8/5.9 trimmed the engine shared PCH, so the game-facing headers the
// runtime sources rely on (UWorld, ConstructorHelpers, Material, PackageName)
// are no longer pulled in implicitly. Listing them once keeps the sources free
// of per-file include noise.

#pragma once

#include "CoreMinimal.h"

// UObject / engine basics
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "UObject/ConstructorHelpers.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"

// Actors and components
#include "GameFramework/Actor.h"
#include "GameFramework/Info.h"
#include "Components/SceneComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Components/BoxComponent.h"
#include "Components/StaticMeshComponent.h"

// Assets used by the component defaults
#include "Engine/StaticMesh.h"
#include "Engine/Texture2D.h"
#include "Engine/Texture.h"
#include "Materials/Material.h"
#include "Materials/MaterialInterface.h"
#include "Materials/MaterialInstanceDynamic.h"

// Rendering / scene proxy plumbing
#include "PrimitiveSceneProxy.h"
#include "MeshBatch.h"
#include "MeshElementCollector.h"
#include "SceneManagement.h"
#include "SceneInterface.h"
#include "SceneView.h"
#include "RenderResource.h"
#include "RHI.h"
#include "RHIResources.h"
#include "RenderGraphUtils.h"
#include "GlobalShader.h"
#include "UniformBuffer.h"

// Streaming and subsystems
#include "Engine/AssetManager.h"
#include "Engine/StreamableManager.h"
#include "Subsystems/WorldSubsystem.h"

// Gameplay tags
#include "GameplayTagContainer.h"
#include "GameplayTagsManager.h"
