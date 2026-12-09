// Copyright (c) 2026 Splat Renderer contributors.
// SPDX-License-Identifier: MIT
//
// Editor console commands used to validate SOG decoding without going through
// the content browser:
//
//   Splat.TestSog <path-to.sog-or-folder>
//
// Prints splat count, bounds, scale/opacity/colour ranges and timings, then
// fails loudly if the bundle cannot be read.

#include "CoreMinimal.h"

#if WITH_EDITOR

#include "Sog/SogReader.h"

#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "Misc/Paths.h"

DEFINE_LOG_CATEGORY_STATIC(LogSplatRendererSogTest, Log, All);

namespace
{
	void TestSogCommand(const TArray<FString>& Args)
	{
		if (Args.Num() < 1)
		{
			UE_LOG(LogSplatRendererSogTest, Error, TEXT("usage: Splat.TestSog <path to .sog or SOG folder>"));
			return;
		}

		// -ExecCmds parsing can leave quotes or a trailing separator on the token.
		FString Path = Args[0];
		Path.TrimStartAndEndInline();
		Path.RemoveFromStart(TEXT("\""));
		Path.RemoveFromEnd(TEXT("\""));
		Path.RemoveFromEnd(TEXT(";"));
		Path.RemoveFromEnd(TEXT(","));
		Path.TrimEndInline();
		const double StartMeta = FPlatformTime::Seconds();

		FSogMeta Meta;
		FString Error;
		if (!SplatRendererSog::ReadMeta(Path, Meta, Error))
		{
			UE_LOG(LogSplatRendererSogTest, Error, TEXT("ReadMeta failed: %s"), *Error);
			return;
		}

		const double StartSplats = FPlatformTime::Seconds();

		FSogSplatArrays Splats;
		if (!SplatRendererSog::ReadSplats(Path, Meta, Splats, Error))
		{
			UE_LOG(LogSplatRendererSogTest, Error, TEXT("ReadSplats failed: %s"), *Error);
			return;
		}

		const double End = FPlatformTime::Seconds();

		FVector3f BoundsMin(TNumericLimits<float>::Max());
		FVector3f BoundsMax(-TNumericLimits<float>::Max());
		FVector3d ScaleSum = FVector3d::ZeroVector;
		float MinOpacity = TNumericLimits<float>::Max();
		float MaxOpacity = -TNumericLimits<float>::Max();
		FVector3f MinColor(TNumericLimits<float>::Max(), TNumericLimits<float>::Max(), TNumericLimits<float>::Max());
		FVector3f MaxColor(-TNumericLimits<float>::Max(), -TNumericLimits<float>::Max(), -TNumericLimits<float>::Max());
		int32 NonFinite = 0;

		for (int32 Index = 0; Index < Splats.Positions.Num(); ++Index)
		{
			const FVector3f& Position = Splats.Positions[Index];
			const FVector3f& Scale = Splats.Scales[Index];
			const FVector4f& Color = Splats.ColorsAndOpacities[Index];

			if (!Position.ContainsNaN() && !Scale.ContainsNaN())
			{
				BoundsMin = FVector3f(
					FMath::Min(BoundsMin.X, Position.X),
					FMath::Min(BoundsMin.Y, Position.Y),
					FMath::Min(BoundsMin.Z, Position.Z));
				BoundsMax = FVector3f(
					FMath::Max(BoundsMax.X, Position.X),
					FMath::Max(BoundsMax.Y, Position.Y),
					FMath::Max(BoundsMax.Z, Position.Z));
			}
			else
			{
				++NonFinite;
			}

			ScaleSum += FVector3d(Scale);
			MinOpacity = FMath::Min(MinOpacity, Color.W);
			MaxOpacity = FMath::Max(MaxOpacity, Color.W);
			MinColor = FVector3f(FMath::Min(MinColor.X, Color.X), FMath::Min(MinColor.Y, Color.Y), FMath::Min(MinColor.Z, Color.Z));
			MaxColor = FVector3f(FMath::Max(MaxColor.X, Color.X), FMath::Max(MaxColor.Y, Color.Y), FMath::Max(MaxColor.Z, Color.Z));
		}

		const double Count = FMath::Max<int32>(1, Splats.Positions.Num());
		const FVector3f MeanScale = FVector3f(ScaleSum / Count);

		UE_LOG(LogSplatRendererSogTest, Display, TEXT("--- SOG decode report ---"));
		UE_LOG(LogSplatRendererSogTest, Display, TEXT("path            : %s"), *Path);
		UE_LOG(LogSplatRendererSogTest, Display, TEXT("version         : %d (generator '%s')"), Meta.Version, *Meta.Generator);
		UE_LOG(LogSplatRendererSogTest, Display, TEXT("splats          : %lld (decoded %d)"), Meta.Count, Splats.Positions.Num());
		UE_LOG(LogSplatRendererSogTest, Display, TEXT("sh bands        : %d (not imported)"), Meta.SHBands);
		UE_LOG(LogSplatRendererSogTest, Display, TEXT("bounds min      : %s"), *BoundsMin.ToString());
		UE_LOG(LogSplatRendererSogTest, Display, TEXT("bounds max      : %s"), *BoundsMax.ToString());
		UE_LOG(LogSplatRendererSogTest, Display, TEXT("mean scale      : %s"), *MeanScale.ToString());
		UE_LOG(LogSplatRendererSogTest, Display, TEXT("opacity range   : %.4f .. %.4f"), MinOpacity, MaxOpacity);
		UE_LOG(LogSplatRendererSogTest, Display, TEXT("colour range    : (%.3f %.3f %.3f) .. (%.3f %.3f %.3f)"),
			MinColor.X, MinColor.Y, MinColor.Z, MaxColor.X, MaxColor.Y, MaxColor.Z);
		UE_LOG(LogSplatRendererSogTest, Display, TEXT("non finite      : %d"), NonFinite);
		UE_LOG(LogSplatRendererSogTest, Display, TEXT("time            : meta %.1f ms, splats %.1f ms"), (StartSplats - StartMeta) * 1000.0, (End - StartSplats) * 1000.0);

		if (Splats.Positions.Num() != Meta.Count)
		{
			UE_LOG(LogSplatRendererSogTest, Error, TEXT("decoded count does not match meta.count"));
		}
		if (NonFinite > 0)
		{
			UE_LOG(LogSplatRendererSogTest, Error, TEXT("%d splats had non finite data"), NonFinite);
		}
		if ((BoundsMax - BoundsMin).GetAbsMin() <= 0.0f)
		{
			UE_LOG(LogSplatRendererSogTest, Error, TEXT("splat bounds are degenerate"));
		}
	}

	FAutoConsoleCommand GSogTestCommand(
		TEXT("Splat.TestSog"),
		TEXT("Decode a SOG bundle and log statistics. Usage: Splat.TestSog <path>"),
		FConsoleCommandWithArgsDelegate::CreateStatic(&TestSogCommand));
}

#endif // WITH_EDITOR
