// Copyright (c) 2026 Splat Renderer contributors.
// SPDX-License-Identifier: MIT
//
//   Splat.GenerateSynthetic <splats> <output.ply> [radius] [shells]
//
// Writes a binary PLY in the standard 3DGS layout. Used to stress the stream
// builder and the runtime budget with scenes far larger than any sample file:
// 100M splats is a 5.6 GB file and takes a few minutes to build.

#include "CoreMinimal.h"

#if WITH_EDITOR

#include "HAL/IConsoleManager.h"
#include "HAL/PlatformFileManager.h"
#include "HAL/PlatformTime.h"

DEFINE_LOG_CATEGORY_STATIC(LogGSSynthetic, Log, All);

namespace
{
	struct FSyntheticSplat
	{
		float X, Y, Z;
		float Dc0, Dc1, Dc2;
		float Opacity;
		float Scale0, Scale1, Scale2;
		float Rot0, Rot1, Rot2, Rot3;
	};

	void GenerateSyntheticCommand(const TArray<FString>& Args)
	{
		if (Args.Num() < 2)
		{
			UE_LOG(LogGSSynthetic, Error, TEXT("用法: Splat.GenerateSynthetic <生成多少个点> <输出.ply> [半径=1000] [层数=4]\n"
			     "    造一个假的测试场景用，不是日常用的。"));
			return;
		}

		int64 Count = FCString::Atoi64(*Args[0]);
		const FString OutputPath = Args[1];
		const float Radius = Args.Num() > 2 ? FCString::Atof(*Args[2]) : 2000.0f;
		const int32 Shells = Args.Num() > 3 ? FMath::Max(FCString::Atoi(*Args[3]), 1) : 4;

		if (Count <= 0)
		{
			UE_LOG(LogGSSynthetic, Error, TEXT("Splat count must be positive."));
			return;
		}

		TUniquePtr<IFileHandle> Handle(FPlatformFileManager::Get().GetPlatformFile().OpenWrite(*OutputPath, false, false));
		if (!Handle)
		{
			UE_LOG(LogGSSynthetic, Error, TEXT("Unable to open '%s' for writing."), *OutputPath);
			return;
		}

		const FString Header = FString::Printf(
			TEXT("ply\nformat binary_little_endian 1.0\nelement vertex %lld\n")
			TEXT("property float x\nproperty float y\nproperty float z\n")
			TEXT("property float f_dc_0\nproperty float f_dc_1\nproperty float f_dc_2\n")
			TEXT("property float opacity\n")
			TEXT("property float scale_0\nproperty float scale_1\nproperty float scale_2\n")
			TEXT("property float rot_0\nproperty float rot_1\nproperty float rot_2\nproperty float rot_3\n")
			TEXT("end_header\n"), Count);

		const FTCHARToUTF8 HeaderUtf8(*Header);
		Handle->Write(reinterpret_cast<const uint8*>(HeaderUtf8.Get()), HeaderUtf8.Length());

		FRandomStream Random(1337);
		const double Start = FPlatformTime::Seconds();

		constexpr int32 BatchSize = 65536;
		TArray<FSyntheticSplat> Batch;
		Batch.SetNumUninitialized(BatchSize);

		int64 Written = 0;
		while (Written < Count)
		{
			const int32 ThisBatch = static_cast<int32>(FMath::Min<int64>(BatchSize, Count - Written));
			for (int32 Index = 0; Index < ThisBatch; ++Index)
			{
				// Points live on a set of concentric shells so the octree actually
				// has depth: a uniform ball would collapse into one huge cell.
				const int32 Shell = Random.RandRange(0, Shells - 1);
				const float ShellRadius = Radius * (0.35f + 0.65f * static_cast<float>(Shell + 1) / Shells);

				FVector Direction(
					Random.FRandRange(-1.0f, 1.0f),
					Random.FRandRange(-1.0f, 1.0f),
					Random.FRandRange(-1.0f, 1.0f));
				Direction.Normalize();

				const float Jitter = Radius * 0.02f;
				FSyntheticSplat& Splat = Batch[Index];
				Splat.X = Direction.X * ShellRadius + Random.FRandRange(-Jitter, Jitter);
				Splat.Y = Direction.Y * ShellRadius + Random.FRandRange(-Jitter, Jitter);
				Splat.Z = Direction.Z * ShellRadius + Random.FRandRange(-Jitter, Jitter);

				const float Hue = FMath::Clamp(Splat.Z / Radius * 0.5f + 0.5f, 0.0f, 1.0f);
				const FLinearColor Color = FLinearColor::MakeFromHSV8(static_cast<uint8>(Hue * 255.0f), 200, 230);
				Splat.Dc0 = (Color.R - 0.5f) / 0.28209479177387814f;
				Splat.Dc1 = (Color.G - 0.5f) / 0.28209479177387814f;
				Splat.Dc2 = (Color.B - 0.5f) / 0.28209479177387814f;

				Splat.Opacity = 2.0f;
				// Log space: exp(-3.5) is roughly 3 cm for a scene authored in metres.
				const float Scale = -3.5f;
				Splat.Scale0 = Scale;
				Splat.Scale1 = Scale;
				Splat.Scale2 = Scale;
				Splat.Rot0 = 1.0f;
				Splat.Rot1 = 0.0f;
				Splat.Rot2 = 0.0f;
				Splat.Rot3 = 0.0f;
			}

			Handle->Write(reinterpret_cast<const uint8*>(Batch.GetData()), static_cast<int64>(ThisBatch) * sizeof(FSyntheticSplat));
			Written += ThisBatch;

			if ((Written % (BatchSize * 64)) == 0)
			{
				UE_LOG(LogGSSynthetic, Log, TEXT("%lld / %lld splats (%.1fs)"),
					Written, Count, FPlatformTime::Seconds() - Start);
			}
		}

		Handle->Flush(true);
		const int64 Bytes = Handle->Size();
		Handle.Reset();

		UE_LOG(LogGSSynthetic, Display, TEXT("Wrote %lld splats to '%s' (%.1f MB) in %.1fs"),
			Count, *OutputPath, static_cast<double>(Bytes) / (1024.0 * 1024.0), FPlatformTime::Seconds() - Start);
	}
}

static FAutoConsoleCommand GGenerateSyntheticCommand(
	TEXT("Splat.GenerateSynthetic"),
	TEXT("Writes a synthetic binary PLY: Splat.GenerateSynthetic <splats> <output.ply> [radius] [shells]"),
	FConsoleCommandWithArgsDelegate::CreateStatic(&GenerateSyntheticCommand));

#endif // WITH_EDITOR
