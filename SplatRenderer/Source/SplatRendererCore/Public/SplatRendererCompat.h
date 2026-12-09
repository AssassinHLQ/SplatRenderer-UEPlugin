// Copyright (c) 2026 Splat Renderer contributors.
// SPDX-License-Identifier: MIT
//
// Small helpers for building the same source against Unreal Engine 5.8 and 5.9.

#pragma once

#include "Runtime/Launch/Resources/Version.h"

#define SPLATRENDERER_UE_AT_LEAST(Major, Minor) \
	(ENGINE_MAJOR_VERSION > (Major) || (ENGINE_MAJOR_VERSION == (Major) && ENGINE_MINOR_VERSION >= (Minor)))
