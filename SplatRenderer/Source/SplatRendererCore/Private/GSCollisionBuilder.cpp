// Copyright (c) 2026 Splat Renderer contributors.
// SPDX-License-Identifier: MIT

#include "GSCollisionBuilder.h"

#include "HAL/PlatformTime.h"
#include "Math/IntVector.h"

DEFINE_LOG_CATEGORY_STATIC(LogGSCollision, Log, All);

namespace SplatCollision
{
	namespace
	{
		/** 256M voxels is 256 MB of occupancy; beyond that the tool asks for a
		 *  larger voxel size instead of silently eating all the memory. */
		constexpr int64 MaxVoxels = 256ll << 20;
		constexpr int32 MaxSmoothingIterations = 8;

		struct FGrid
		{
			FVector3f Origin = FVector3f::ZeroVector;
			float VoxelSize = 5.0f;
			FIntVector Dim = FIntVector::ZeroValue;
			TArray<uint8> Solid;

			FORCEINLINE int64 Index(int32 X, int32 Y, int32 Z) const
			{
				return (static_cast<int64>(Z) * Dim.Y + Y) * Dim.X + X;
			}

			FORCEINLINE bool InRange(int32 X, int32 Y, int32 Z) const
			{
				return X >= 0 && Y >= 0 && Z >= 0 && X < Dim.X && Y < Dim.Y && Z < Dim.Z;
			}

			FORCEINLINE uint8 Get(int32 X, int32 Y, int32 Z) const
			{
				return InRange(X, Y, Z) ? Solid[Index(X, Y, Z)] : 0;
			}

			FORCEINLINE void Set(int32 X, int32 Y, int32 Z, uint8 Value)
			{
				if (InRange(X, Y, Z))
				{
					Solid[Index(X, Y, Z)] = Value;
				}
			}

			FORCEINLINE FVector3f VoxelCenter(int32 X, int32 Y, int32 Z) const
			{
				return Origin + FVector3f((X + 0.5f) * VoxelSize, (Y + 0.5f) * VoxelSize, (Z + 0.5f) * VoxelSize);
			}

			FORCEINLINE FIntVector ToVoxel(const FVector3f& Position) const
			{
				const FVector3f Local = (Position - Origin) / VoxelSize;
				return FIntVector(FMath::FloorToInt(Local.X), FMath::FloorToInt(Local.Y), FMath::FloorToInt(Local.Z));
			}
		};

		void Dilate6(FGrid& Grid, int32 Iterations)
		{
			if (Iterations <= 0)
			{
				return;
			}

			TArray<uint8> Scratch;
			Scratch.SetNumUninitialized(Grid.Solid.Num());

			for (int32 Iteration = 0; Iteration < Iterations; ++Iteration)
			{
				FMemory::Memcpy(Scratch.GetData(), Grid.Solid.GetData(), Grid.Solid.Num());

				for (int32 Z = 0; Z < Grid.Dim.Z; ++Z)
				{
					for (int32 Y = 0; Y < Grid.Dim.Y; ++Y)
					{
						for (int32 X = 0; X < Grid.Dim.X; ++X)
						{
							const int64 Index = Grid.Index(X, Y, Z);
							if (Scratch[Index])
							{
								continue;
							}

							if ((X > 0 && Scratch[Index - 1])
								|| (X + 1 < Grid.Dim.X && Scratch[Index + 1])
								|| (Y > 0 && Scratch[Index - Grid.Dim.X])
								|| (Y + 1 < Grid.Dim.Y && Scratch[Index + Grid.Dim.X])
								|| (Z > 0 && Scratch[Index - static_cast<int64>(Grid.Dim.X) * Grid.Dim.Y])
								|| (Z + 1 < Grid.Dim.Z && Scratch[Index + static_cast<int64>(Grid.Dim.X) * Grid.Dim.Y]))
							{
								Grid.Solid[Index] = 1;
							}
						}
					}
				}
			}
		}

		/** Flood fills the empty space reachable from the grid boundary. */
		void FloodOutside(FGrid& Grid, TArray<uint8>& OutReached)
		{
			OutReached.Init(0, Grid.Solid.Num());

			TArray<int32> Queue;
			Queue.Reserve(1 << 16);

			auto Seed = [&](int32 X, int32 Y, int32 Z)
			{
				if (!Grid.InRange(X, Y, Z))
				{
					return;
				}

				const int64 Index = Grid.Index(X, Y, Z);
				if (Grid.Solid[Index] || OutReached[Index])
				{
					return;
				}

				OutReached[Index] = 1;
				Queue.Add(static_cast<int32>(Index));
			};

			for (int32 Z = 0; Z < Grid.Dim.Z; ++Z)
			{
				for (int32 Y = 0; Y < Grid.Dim.Y; ++Y)
				{
					Seed(0, Y, Z);
					Seed(Grid.Dim.X - 1, Y, Z);
				}
				for (int32 X = 0; X < Grid.Dim.X; ++X)
				{
					Seed(X, 0, Z);
					Seed(X, Grid.Dim.Y - 1, Z);
				}
			}

			for (int32 Y = 0; Y < Grid.Dim.Y; ++Y)
			{
				for (int32 X = 0; X < Grid.Dim.X; ++X)
				{
					Seed(X, Y, 0);
					Seed(X, Y, Grid.Dim.Z - 1);
				}
			}

			const int64 Slice = static_cast<int64>(Grid.Dim.X) * Grid.Dim.Y;
			for (int32 Read = 0; Read < Queue.Num(); ++Read)
			{
				const int64 Index = Queue[Read];
				const int32 Z = static_cast<int32>(Index / Slice);
				const int32 Remaining = static_cast<int32>(Index % Slice);
				const int32 Y = Remaining / Grid.Dim.X;
				const int32 X = Remaining % Grid.Dim.X;

				auto Visit = [&](int32 NX, int32 NY, int32 NZ)
				{
					if (!Grid.InRange(NX, NY, NZ))
					{
						return;
					}

					const int64 Neighbor = Grid.Index(NX, NY, NZ);
					if (Grid.Solid[Neighbor] || OutReached[Neighbor])
					{
						return;
					}

					OutReached[Neighbor] = 1;
					Queue.Add(static_cast<int32>(Neighbor));
				};

				Visit(X - 1, Y, Z);
				Visit(X + 1, Y, Z);
				Visit(X, Y - 1, Z);
				Visit(X, Y + 1, Z);
				Visit(X, Y, Z - 1);
				Visit(X, Y, Z + 1);
			}
		}

		void ApplyExternalFill(FGrid& Grid, float FillSize)
		{
			const int32 Iterations = FMath::Clamp(FMath::RoundToInt(FillSize / Grid.VoxelSize), 0, 16);
			Dilate6(Grid, Iterations);

			TArray<uint8> Reached;
			FloodOutside(Grid, Reached);

			int32 Sealed = 0;
			for (int32 Index = 0; Index < Grid.Solid.Num(); ++Index)
			{
				if (!Grid.Solid[Index] && !Reached[Index])
				{
					Grid.Solid[Index] = 1;
					++Sealed;
				}
			}

			UE_LOG(LogGSCollision, Log, TEXT("从外面封口：先加粗了 %d 格，堵上了 %d 格空洞"), Iterations, Sealed);
		}

		void ApplyFloorFill(FGrid& Grid)
		{
			int32 Filled = 0;
			for (int32 Y = 0; Y < Grid.Dim.Y; ++Y)
			{
				for (int32 X = 0; X < Grid.Dim.X; ++X)
				{
					int32 Lowest = INDEX_NONE;
					for (int32 Z = 0; Z < Grid.Dim.Z; ++Z)
					{
						if (Grid.Get(X, Y, Z))
						{
							Lowest = Z;
							break;
						}
					}

					if (Lowest == INDEX_NONE)
					{
						continue;
					}

					for (int32 Z = 0; Z < Lowest; ++Z)
					{
						Grid.Set(X, Y, Z, 1);
						++Filled;
					}
				}
			}

			UE_LOG(LogGSCollision, Log, TEXT("地面填实：在表面以下填了 %d 格"), Filled);
		}

		void ApplyCarve(FGrid& Grid, const FSettings& Settings)
		{
			const int32 HeightVoxels = FMath::Max(FMath::RoundToInt(Settings.CarveHeight / Grid.VoxelSize), 1);
			const int32 RadiusVoxels = FMath::Max(FMath::RoundToInt(Settings.CarveRadius / Grid.VoxelSize), 0);

			const FIntVector Seed = Grid.ToVoxel(Settings.Seed);
			if (!Grid.InRange(Seed.X, Seed.Y, Seed.Z))
			{
				UE_LOG(LogGSCollision, Warning,
					TEXT("「从哪开始掏」填的位置 (%.1f, %.1f, %.1f) 在模型外面，没法掏洞"),
					Settings.Seed.X, Settings.Seed.Y, Settings.Seed.Z);
				return;
			}

			auto HasClearance = [&](int32 X, int32 Y, int32 Z)
			{
				if (Grid.Get(X, Y, Z))
				{
					return false;
				}

				if (Z + HeightVoxels >= Grid.Dim.Z)
				{
					return false;
				}

				for (int32 Step = 1; Step < HeightVoxels; ++Step)
				{
					if (Grid.Get(X, Y, Z + Step))
					{
						return false;
					}
				}

				return true;
			};

			TArray<uint8> Visited;
			Visited.Init(0, Grid.Solid.Num());

			TArray<int32> Queue;
			Queue.Reserve(1 << 16);

			const int32 StartZ = Seed.Z;

			auto Push = [&](int32 X, int32 Y, int32 Z)
			{
				if (X < 0 || Y < 0 || Z < 0 || X >= Grid.Dim.X || Y >= Grid.Dim.Y || Z >= Grid.Dim.Z)
				{
					return;
				}

				const int64 Index = Grid.Index(X, Y, Z);
				if (Visited[Index] || !HasClearance(X, Y, Z))
				{
					return;
				}

				Visited[Index] = 1;
				Queue.Add(static_cast<int32>(Index));
			};

			// Start a little below the seed so a capsule spawned on the floor is not
			// rejected by its own clearance test.
			Push(Seed.X, Seed.Y, StartZ);

			const int64 Slice = static_cast<int64>(Grid.Dim.X) * Grid.Dim.Y;
			for (int32 Read = 0; Read < Queue.Num(); ++Read)
			{
				const int64 Index = Queue[Read];
				const int32 Z = static_cast<int32>(Index / Slice);
				const int32 Remaining = static_cast<int32>(Index % Slice);
				const int32 Y = Remaining / Grid.Dim.X;
				const int32 X = Remaining % Grid.Dim.X;

				Push(X - 1, Y, Z);
				Push(X + 1, Y, Z);
				Push(X, Y - 1, Z);
				Push(X, Y + 1, Z);
				Push(X, Y, Z - 1);
				Push(X, Y, Z + 1);
			}

			int32 Cleared = 0;
			const int32 RadiusSquared = RadiusVoxels * RadiusVoxels;
			for (int32 Read = 0; Read < Queue.Num(); ++Read)
			{
				const int64 Index = Queue[Read];
				const int32 Z = static_cast<int32>(Index / Slice);
				const int32 Remaining = static_cast<int32>(Index % Slice);
				const int32 Y = Remaining / Grid.Dim.X;
				const int32 X = Remaining % Grid.Dim.X;

				for (int32 DY = -RadiusVoxels; DY <= RadiusVoxels; ++DY)
				{
					for (int32 DX = -RadiusVoxels; DX <= RadiusVoxels; ++DX)
					{
						if (DX * DX + DY * DY > RadiusSquared)
						{
							continue;
						}

						for (int32 DZ = 0; DZ < HeightVoxels; ++DZ)
						{
							if (Grid.Get(X + DX, Y + DY, Z + DZ))
							{
								Grid.Set(X + DX, Y + DY, Z + DZ, 0);
								++Cleared;
							}
						}
					}
				}
			}

			UE_LOG(LogGSCollision, Log, TEXT("掏洞：一共掏出 %d 格能走的空间，清掉了 %d 格实心"), Queue.Num(), Cleared);
		}

		void ExtractSurface(const FGrid& Grid, FMeshData& OutMesh, int32 SmoothIterations)
		{
			// Corner grid is one larger than the voxel grid on every axis.
			const int64 CornerX = Grid.Dim.X + 1;
			const int64 CornerY = Grid.Dim.Y + 1;

			TMap<int64, int32> CornerToVertex;
			CornerToVertex.Reserve(1 << 16);

			auto CornerVertex = [&](int32 X, int32 Y, int32 Z) -> int32
			{
				const int64 Key = (static_cast<int64>(Z) * CornerY + Y) * CornerX + X;

				if (const int32* Existing = CornerToVertex.Find(Key))
				{
					return *Existing;
				}

				const int32 NewIndex = OutMesh.Vertices.Add(
					Grid.Origin + FVector3f(X * Grid.VoxelSize, Y * Grid.VoxelSize, Z * Grid.VoxelSize));
				CornerToVertex.Add(Key, NewIndex);
				return NewIndex;
			};

			auto AddQuad = [&](int32 X0, int32 Y0, int32 Z0, int32 X1, int32 Y1, int32 Z1, int32 X2, int32 Y2, int32 Z2, int32 X3, int32 Y3, int32 Z3)
			{
				const int32 A = CornerVertex(X0, Y0, Z0);
				const int32 B = CornerVertex(X1, Y1, Z1);
				const int32 C = CornerVertex(X2, Y2, Z2);
				const int32 D = CornerVertex(X3, Y3, Z3);

				OutMesh.Triangles.Add(A); OutMesh.Triangles.Add(B); OutMesh.Triangles.Add(C);
				OutMesh.Triangles.Add(A); OutMesh.Triangles.Add(C); OutMesh.Triangles.Add(D);
			};

			for (int32 Z = 0; Z < Grid.Dim.Z; ++Z)
			{
				for (int32 Y = 0; Y < Grid.Dim.Y; ++Y)
				{
					for (int32 X = 0; X < Grid.Dim.X; ++X)
					{
						if (!Grid.Get(X, Y, Z))
						{
							continue;
						}

						// -X
						if (!Grid.Get(X - 1, Y, Z))
						{
							AddQuad(X, Y, Z, X, Y, Z + 1, X, Y + 1, Z + 1, X, Y + 1, Z);
						}
						// +X
						if (!Grid.Get(X + 1, Y, Z))
						{
							AddQuad(X + 1, Y, Z, X + 1, Y + 1, Z, X + 1, Y + 1, Z + 1, X + 1, Y, Z + 1);
						}
						// -Y
						if (!Grid.Get(X, Y - 1, Z))
						{
							AddQuad(X, Y, Z, X + 1, Y, Z, X + 1, Y, Z + 1, X, Y, Z + 1);
						}
						// +Y
						if (!Grid.Get(X, Y + 1, Z))
						{
							AddQuad(X, Y + 1, Z, X, Y + 1, Z + 1, X + 1, Y + 1, Z + 1, X + 1, Y + 1, Z);
						}
						// -Z
						if (!Grid.Get(X, Y, Z - 1))
						{
							AddQuad(X, Y, Z, X, Y + 1, Z, X + 1, Y + 1, Z, X + 1, Y, Z);
						}
						// +Z
						if (!Grid.Get(X, Y, Z + 1))
						{
							AddQuad(X, Y, Z + 1, X + 1, Y, Z + 1, X + 1, Y + 1, Z + 1, X, Y + 1, Z + 1);
						}
					}
				}
			}

			// Laplacian smoothing: collision that follows the splat surface instead of
			// the voxel steps. Border vertices move too, so the mesh shrinks slightly.
			const int32 Iterations = FMath::Clamp(SmoothIterations, 0, MaxSmoothingIterations);
			if (Iterations > 0 && OutMesh.Vertices.Num() > 0)
			{
				for (int32 Iteration = 0; Iteration < Iterations; ++Iteration)
				{
					TArray<FVector3f> Sum;
					TArray<int32> Count;
					Sum.Init(FVector3f::ZeroVector, OutMesh.Vertices.Num());
					Count.Init(0, OutMesh.Vertices.Num());

					auto Accumulate = [&](int32 A, int32 B)
					{
						Sum[A] += OutMesh.Vertices[B];
						++Count[A];
					};

					for (int32 Index = 0; Index + 2 < OutMesh.Triangles.Num(); Index += 3)
					{
						const int32 A = OutMesh.Triangles[Index];
						const int32 B = OutMesh.Triangles[Index + 1];
						const int32 C = OutMesh.Triangles[Index + 2];
						Accumulate(A, B); Accumulate(A, C);
						Accumulate(B, A); Accumulate(B, C);
						Accumulate(C, A); Accumulate(C, B);
					}

					for (int32 Index = 0; Index < OutMesh.Vertices.Num(); ++Index)
					{
						if (Count[Index] > 0)
						{
							OutMesh.Vertices[Index] = FMath::Lerp(
								OutMesh.Vertices[Index], Sum[Index] / static_cast<float>(Count[Index]), 0.5f);
						}
					}
				}
			}
		}
	}

	bool BuildCollisionMesh(
		const FGaussianSplatData& Splats,
		const FSettings& Settings,
		FMeshData& OutMesh,
		FBuildResult& OutResult,
		FString& OutError)
	{
		const double StartTime = FPlatformTime::Seconds();

		OutMesh.Vertices.Reset();
		OutMesh.Triangles.Reset();

		if (Splats.SplatCount == 0)
		{
			OutError = TEXT("模型里一个点都没有，没法生成碰撞。");
			return false;
		}

		if (Settings.VoxelSize <= 0.0f)
		{
			OutError = TEXT("「格子大小」必须大于 0。");
			return false;
		}

		// Bounds come from percentiles, not min/max: a handful of stray splats a few
		// kilometres away would otherwise blow the voxel grid up by orders of
		// magnitude. Anything outside the percentile box simply does not voxelise.
		const int32 Total = static_cast<int32>(Splats.SplatCount);
		const int32 SampleStride = FMath::Max(Total / 262144, 1);

		TArray<float> Axis[3];
		for (int32 Index = 0; Index < 3; ++Index)
		{
			Axis[Index].Reserve(Total / SampleStride + 1);
		}

		int32 Usable = 0;
		for (int32 Index = 0; Index < Total; Index += SampleStride)
		{
			if (Splats.ZeroOrderHarmonicsCoefficientsAndOpacities[Index].W < Settings.OpacityThreshold)
			{
				continue;
			}

			const FVector3f& Position = Splats.Positions[Index];
			if (!FMath::IsFinite(Position.X) || !FMath::IsFinite(Position.Y) || !FMath::IsFinite(Position.Z))
			{
				continue;
			}

			Axis[0].Add(Position.X);
			Axis[1].Add(Position.Y);
			Axis[2].Add(Position.Z);
			++Usable;
		}

		if (Usable == 0 || Axis[0].Num() == 0)
		{
			OutError = FString::Printf(TEXT("没有点比 %.3f 更不透明，所以什么都生成不出来。把「多淡的算没东西」调小一点试试。"), Settings.OpacityThreshold);
			return false;
		}

		auto Percentile = [](TArray<float>& Values, float Fraction)
		{
			Values.Sort();
			const int32 Index = FMath::Clamp(FMath::FloorToInt(Values.Num() * Fraction), 0, Values.Num() - 1);
			return Values[Index];
		};

		FVector3f Min;
		FVector3f Max;
		for (int32 Component = 0; Component < 3; ++Component)
		{
			Min[Component] = Percentile(Axis[Component], 0.001f);
			Max[Component] = Percentile(Axis[Component], 0.999f);
		}

		const FVector3f FullExtent = Max - Min;
		UE_LOG(LogGSCollision, Log, TEXT("模型范围（已自动去掉飞点）：%s 到 %s，大小 %.0f x %.0f x %.0f 厘米"),
			*Min.ToString(), *Max.ToString(), FullExtent.X, FullExtent.Y, FullExtent.Z);

		FGrid Grid;
		Grid.VoxelSize = Settings.VoxelSize;
		Grid.Origin = Min - FVector3f(Settings.VoxelSize * 2.0f);

		const FVector3f Size = (Max + FVector3f(Settings.VoxelSize * 2.0f)) - Grid.Origin;
		Grid.Dim = FIntVector(
			FMath::Max(FMath::CeilToInt(Size.X / Settings.VoxelSize) + 1, 1),
			FMath::Max(FMath::CeilToInt(Size.Y / Settings.VoxelSize) + 1, 1),
			FMath::Max(FMath::CeilToInt(Size.Z / Settings.VoxelSize) + 1, 1));

		const int64 VoxelCount = static_cast<int64>(Grid.Dim.X) * Grid.Dim.Y * Grid.Dim.Z;
		if (VoxelCount > MaxVoxels)
		{
			OutError = FString::Printf(
				TEXT("Voxel grid would be %dx%dx%d (%lld voxels, limit %lld). Increase VoxelSize (currently %.1f cm)."),
				Grid.Dim.X, Grid.Dim.Y, Grid.Dim.Z, VoxelCount, MaxVoxels, Settings.VoxelSize);
			return false;
		}

		Grid.Solid.Init(0, static_cast<int32>(VoxelCount));

		// Occupancy: a splat fills the voxels its 2-sigma ellipsoid touches.
		int32 Marked = 0;
		for (int32 Index = 0; Index < static_cast<int32>(Splats.SplatCount); ++Index)
		{
			const FVector4f& Color = Splats.ZeroOrderHarmonicsCoefficientsAndOpacities[Index];
			if (Color.W < Settings.OpacityThreshold)
			{
				continue;
			}

			const FVector3f& Position = Splats.Positions[Index];
			const FVector3f& Scale = Splats.Scales[Index];
			const FQuat4f& Rotation = Splats.Orientations[Index];

			const float Radius = FMath::Max(Scale.GetMax() * 2.0f, Settings.VoxelSize * 0.5f);
			const FIntVector Low = Grid.ToVoxel(Position - FVector3f(Radius));
			const FIntVector High = Grid.ToVoxel(Position + FVector3f(Radius));

			const int64 SpanX = static_cast<int64>(High.X) - Low.X + 1;
			const int64 SpanY = static_cast<int64>(High.Y) - Low.Y + 1;
			const int64 SpanZ = static_cast<int64>(High.Z) - Low.Z + 1;

			if (SpanX * SpanY * SpanZ > 4096)
			{
				// A splat far larger than the voxel size: marking its whole AABB would
				// melt the scene, so only its centre cell becomes solid.
				const FIntVector Center = Grid.ToVoxel(Position);
				if (Grid.InRange(Center.X, Center.Y, Center.Z))
				{
					const int64 VoxelIndex = Grid.Index(Center.X, Center.Y, Center.Z);
					if (!Grid.Solid[VoxelIndex])
					{
						Grid.Solid[VoxelIndex] = 1;
						++Marked;
					}
				}
				continue;
			}

			const FQuat4f Inverse = Rotation.Inverse();
			const FVector3f SafeScale(
				FMath::Max(Scale.X, 1e-4f), FMath::Max(Scale.Y, 1e-4f), FMath::Max(Scale.Z, 1e-4f));

			for (int32 Z = Low.Z; Z <= High.Z; ++Z)
			{
				for (int32 Y = Low.Y; Y <= High.Y; ++Y)
				{
					for (int32 X = Low.X; X <= High.X; ++X)
					{
						if (!Grid.InRange(X, Y, Z))
						{
							continue;
						}

						const FVector3f Local = Inverse.RotateVector(Grid.VoxelCenter(X, Y, Z) - Position);
						const float Normalized =
							(Local.X * Local.X) / (SafeScale.X * SafeScale.X)
							+ (Local.Y * Local.Y) / (SafeScale.Y * SafeScale.Y)
							+ (Local.Z * Local.Z) / (SafeScale.Z * SafeScale.Z);

						if (Normalized <= 4.0f)
						{
							const int64 VoxelIndex = Grid.Index(X, Y, Z);
							if (!Grid.Solid[VoxelIndex])
							{
								Grid.Solid[VoxelIndex] = 1;
								++Marked;
							}
						}
					}
				}
			}
		}

		if (Marked == 0)
		{
			OutError = TEXT("一个实心格子都没算出来。把「格子大小」调大一点，或者把「多淡的算没东西」调小一点。");
			return false;
		}

		UE_LOG(LogGSCollision, Log, TEXT("体素化：%d 个点变成了 %d 个实心格子，网格 %dx%dx%d"),
			Marked, Usable, Grid.Dim.X, Grid.Dim.Y, Grid.Dim.Z);

		if (Settings.FillMode == EFillMode::External)
		{
			ApplyExternalFill(Grid, Settings.FillSize);
		}
		else if (Settings.FillMode == EFillMode::Floor)
		{
			ApplyFloorFill(Grid);
		}

		if (Settings.bCarve)
		{
			ApplyCarve(Grid, Settings);
		}

		ExtractSurface(Grid, OutMesh, Settings.SmoothIterations);

		int32 SolidCount = 0;
		for (int32 Index = 0; Index < Grid.Solid.Num(); ++Index)
		{
			SolidCount += Grid.Solid[Index] ? 1 : 0;
		}

		OutResult.GridSize = Grid.Dim;
		OutResult.SolidVoxels = SolidCount;
		OutResult.Vertices = OutMesh.Vertices.Num();
		OutResult.Triangles = OutMesh.Triangles.Num() / 3;
		OutResult.Seconds = FPlatformTime::Seconds() - StartTime;

		if (OutMesh.Vertices.Num() > 0)
		{
			FBox3f Bounds(ForceInit);
			for (const FVector3f& Vertex : OutMesh.Vertices)
			{
				Bounds += Vertex;
			}
			OutResult.Bounds = Bounds;
		}

		if (OutResult.Triangles == 0)
		{
			OutError = TEXT("没能从格子里提取出任何表面，所以没有碰撞体。");
			return false;
		}

		return true;
	}
}
