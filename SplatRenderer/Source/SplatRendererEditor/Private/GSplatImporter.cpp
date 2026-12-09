#include "GSplatImporter.h"
#include "CSGaussianSplatImportData.h"
#include "GSplatFactory.h"

#if WITH_EDITOR

#include "GaussianData.h"
#include "SplatRendererEditorModule.h"

#include "Sog/SogReader.h"
#include "Formats/SplatReaders.h"
#include "Formats/FormatUtils.h"

#include "HAL/FileManager.h"
#include "Misc/Paths.h"

#include "Async/ParallelFor.h"

#include <happly.h>


bool GSplatImporter::ParsePly(const FString& Filename, UCSGaussianSplatImportData& ImportData, happly::PLYData** OutPlyData)
{
	try
	{
		std::string file = std::string(TCHAR_TO_UTF8(*Filename));
		*OutPlyData = new happly::PLYData(file);
	}
	catch (std::runtime_error e)
	{
		UE_LOG(LogGSplatEditor, Error, TEXT("Failed to import splat: Exception raised: %hs"), e.what())
			return false;
	}

	check(*OutPlyData);
	happly::PLYData& ply = **OutPlyData;

	// Check ply has required data
	if (!ply.hasElement("vertex"))
	{
		UE_LOG(LogGSplatEditor, Error, TEXT("Failed to import splat: Ply did not contain any vertices."))
			return false;
	}
	auto& vertices = ply.getElement("vertex");
	if (vertices.count == 0)
	{
		UE_LOG(LogGSplatEditor, Error, TEXT("Failed to import splat: Ply did not contain any vertices."))
			return false;
	}

	ImportData.NumSplats = vertices.count;

	if (!(vertices.hasPropertyType<float>("x")
		&& vertices.hasPropertyType<float>("y")
		&& vertices.hasPropertyType<float>("z")))
	{
		UE_LOG(LogGSplatEditor, Error, TEXT("Failed to import splat: Failed to find required field (position). Expected float fields x, y, z."))
			return false;
	}

	if (!((vertices.hasPropertyType<float>("f_dc_0")
		&& vertices.hasPropertyType<float>("f_dc_1")
		&& vertices.hasPropertyType<float>("f_dc_2"))
		|| (vertices.hasPropertyType<uint8_t>("red")
			&& vertices.hasPropertyType<uint8_t>("green")
			&& vertices.hasPropertyType<uint8_t>("blue"))))
	{
		UE_LOG(LogGSplatEditor, Error, TEXT("Failed to import splat: Failed to find required field (color). Expected [float field f_dc_0, f_dc_1, f_dc_2] or [uint8 field red, green, blue]."))
			return false;
	}

	if (!(vertices.hasProperty("opacity") || vertices.hasPropertyType<uint8_t>("opacity")))
	{
		UE_LOG(LogGSplatEditor, Error, TEXT("Failed to import splat: Failed to find required field (opacity). Expected [float field opacity] or [uint8 field opacity]."))
			return false;
	}

	if (!(vertices.hasPropertyType<float>("scale_0")
		&& vertices.hasPropertyType<float>("scale_1")
		&& vertices.hasPropertyType<float>("scale_2")))
	{
		UE_LOG(LogGSplatEditor, Error, TEXT("Failed to import splat: Failed to find required field (scale). Expected float fields scale_0, scale_0, scale_0."))
			return false;
	}

	if (!(vertices.hasPropertyType<float>("rot_0")
		&& vertices.hasPropertyType<float>("rot_1")
		&& vertices.hasPropertyType<float>("rot_2")
		&& vertices.hasPropertyType<float>("rot_3")))
	{
		UE_LOG(LogGSplatEditor, Error, TEXT("Failed to import splat: Failed to find required field (rotation). Expected float fields rot_0, rot_1, rot_2, rot_3."))
			return false;
	}

	// Check support for optional properties
	ImportData.bHasNormals = (vertices.hasPropertyType<float>("nx") && vertices.hasPropertyType<float>("ny") && vertices.hasPropertyType<float>("nz"))
		|| (vertices.hasPropertyType<uint8_t>("octa_nx") && vertices.hasPropertyType<uint8_t>("octa_ny"));

	// Skipping high-order SH for now
	ImportData.bHasHighOrderSH = false;

	ImportData.bHasMetallicRoughness = (vertices.hasProperty("metallic") || vertices.hasProperty("metallicFactor"))
		&& (vertices.hasProperty("roughness") || vertices.hasProperty("roughnessFactor"));

	return true;
}

float SwizzleComponent(float InX, float InY, float InZ, ECSGSplatSwizzleAxis Swizzle)
{
	switch (Swizzle)
	{
	case ECSGSplatSwizzleAxis::X:	 return  InX;
	case ECSGSplatSwizzleAxis::Y:	 return  InY;
	case ECSGSplatSwizzleAxis::Z:	 return  InZ;
	case ECSGSplatSwizzleAxis::Xn: return -InX;
	case ECSGSplatSwizzleAxis::Yn: return -InY;
	case ECSGSplatSwizzleAxis::Zn: return -InZ;
	default:
		checkNoEntry();
	}
	return 0.0f;
}

FVector3f SwizzleVector(float InX, float InY, float InZ, const TArray<ECSGSplatSwizzleAxis>& Swizzle)
{
	check(Swizzle.Num() == 3);
	return {
		SwizzleComponent(InX, InY, InZ, Swizzle[0]),
		SwizzleComponent(InX, InY, InZ, Swizzle[1]),
		SwizzleComponent(InX, InY, InZ, Swizzle[2])
	};
}

FVector3f SwizzleVector(const FVector3f& V, const TArray<ECSGSplatSwizzleAxis>& Swizzle)
{
	check(Swizzle.Num() == 3);
	return {
		SwizzleComponent(V.X, V.Y, V.Z, Swizzle[0]),
		SwizzleComponent(V.X, V.Y, V.Z, Swizzle[1]),
		SwizzleComponent(V.X, V.Y, V.Z, Swizzle[2])
	};
}

float SwizzleComponentAbs(float InX, float InY, float InZ, ECSGSplatSwizzleAxis Swizzle)
{
	switch (Swizzle)
	{
	case ECSGSplatSwizzleAxis::X:
	case ECSGSplatSwizzleAxis::Xn: return  InX;
	case ECSGSplatSwizzleAxis::Y:
	case ECSGSplatSwizzleAxis::Yn: return  InY;
	case ECSGSplatSwizzleAxis::Z:
	case ECSGSplatSwizzleAxis::Zn: return  InZ;
	default:
		checkNoEntry();
	}
	return 0.0f;
}

FVector3f SwizzleVectorAbs(float InX, float InY, float InZ, const TArray<ECSGSplatSwizzleAxis>& Swizzle)
{
	check(Swizzle.Num() == 3);
	return {
		SwizzleComponentAbs(InX, InY, InZ, Swizzle[0]),
		SwizzleComponentAbs(InX, InY, InZ, Swizzle[1]),
		SwizzleComponentAbs(InX, InY, InZ, Swizzle[2])
	};
}

FVector3f UnitVectorForAxis(ECSGSplatSwizzleAxis Axis)
{
	switch (Axis)
	{
	case ECSGSplatSwizzleAxis::X:	 return  FVector3f::UnitX();
	case ECSGSplatSwizzleAxis::Y:	 return  FVector3f::UnitY();
	case ECSGSplatSwizzleAxis::Z:	 return  FVector3f::UnitZ();
	case ECSGSplatSwizzleAxis::Xn: return -FVector3f::UnitX();
	case ECSGSplatSwizzleAxis::Yn: return -FVector3f::UnitY();
	case ECSGSplatSwizzleAxis::Zn: return -FVector3f::UnitZ();
	default:
		checkNoEntry();
	}
	return FVector3f::ZeroVector;
}

FVector4f SwizzleQuaternion(float InX, float InY, float InZ, float InW, const TArray<ECSGSplatSwizzleAxis>& Swizzle)
{
	check(Swizzle.Num() == 3);
	FVector3f XAxis = UnitVectorForAxis(Swizzle[0]);
	FVector3f YAxis = UnitVectorForAxis(Swizzle[1]);
	FVector3f ZAxis = UnitVectorForAxis(Swizzle[2]);
	FVector3f XCrossY = XAxis ^ YAxis;
	bool bRightHanded = (XCrossY | ZAxis) > 0;

	return FVector4f{
		SwizzleComponent(InX, InY, InZ, Swizzle[0]),
		SwizzleComponent(InX, InY, InZ, Swizzle[1]),
		SwizzleComponent(InX, InY, InZ, Swizzle[2]),
		bRightHanded ? -InW : InW
	};
}

bool GSplatImporter::ImportPly(const UCSGaussianSplatImportData& ImportData, happly::PLYData* PlyData, FGaussianSplatData& Splats)
{
	if (!PlyData || !PlyData->hasElement("vertex"))
	{
		return false;
	}
	auto& vertices = PlyData->getElement("vertex");

	Splats.bHasNormals = ImportData.bImportNormals;

	// Skipping high-order SH for now
	Splats.bHasHighOrderSH = false;

	Splats.bHasMetallicRoughness = ImportData.bImportMetallicRoughness || ImportData.bPopulateMRWithDefault;

	// Important to declare available optional fields before resizing
	// to ensure optional fields are also resized
	Splats.Resize(vertices.count);

	std::vector<float> x = vertices.getProperty<float>("x");
	std::vector<float> y = vertices.getProperty<float>("y");
	std::vector<float> z = vertices.getProperty<float>("z");

	bool bHasZeroOrderSH = false;
	std::vector<float> dc_x, dc_y, dc_z;
	std::vector<uint8_t> red, green, blue;
	if (vertices.hasProperty("f_dc_0"))
	{
		bHasZeroOrderSH = true;

		dc_x = vertices.getProperty<float>("f_dc_0");
		dc_y = vertices.getProperty<float>("f_dc_1");
		dc_z = vertices.getProperty<float>("f_dc_2");
	}
	else
	{
		bHasZeroOrderSH = false;

		red = vertices.getProperty<uint8_t>("red");
		green = vertices.getProperty<uint8_t>("green");
		blue = vertices.getProperty<uint8_t>("blue");
	}

	bool bCompressedOpacity = false;
	std::vector<float> opacity_float;
	std::vector<uint8_t> opacity_uchar;
	if (vertices.hasPropertyType<float>("opacity"))
	{
		bCompressedOpacity = false;
		opacity_float = vertices.getProperty<float>("opacity");
	}
	else
	{
		bCompressedOpacity = true;
		opacity_uchar = vertices.getProperty<uint8_t>("opacity");
	}

	std::vector<float> scale0 = vertices.getProperty<float>("scale_0");
	std::vector<float> scale1 = vertices.getProperty<float>("scale_1");
	std::vector<float> scale2 = vertices.getProperty<float>("scale_2");

	std::vector<float> rot0 = vertices.getProperty<float>("rot_0");
	std::vector<float> rot1 = vertices.getProperty<float>("rot_1");
	std::vector<float> rot2 = vertices.getProperty<float>("rot_2");
	std::vector<float> rot3 = vertices.getProperty<float>("rot_3");

	bool OctaEncodedNormals = false;
	std::vector<float> nx, ny, nz;
	std::vector<uint8_t> octa_nx, octa_ny;
	if (Splats.bHasNormals)
	{
		if (vertices.hasPropertyType<float>("nx"))
		{
			OctaEncodedNormals = false;
			nx = vertices.getProperty<float>("nx");
			ny = vertices.getProperty<float>("ny");
			nz = vertices.getProperty<float>("nz");
		}
		else
		{
			OctaEncodedNormals = true;
			octa_nx = vertices.getProperty<uint8_t>("octa_nx");
			octa_ny = vertices.getProperty<uint8_t>("octa_ny");
		}
	}

	bool bCompressedPBR = false;
	std::vector<float> metallic_float, roughness_float;
	std::vector<uint8_t> metallic_uchar, roughness_uchar;
	if (ImportData.bHasMetallicRoughness)
	{
		std::string metallicProperty = vertices.hasProperty("metallic") ? "metallic" : "metallicFactor";
		std::string roughnessProperty = vertices.hasProperty("roughness") ? "roughness" : "roughnessFactor";
		if (vertices.hasPropertyType<float>(metallicProperty) && vertices.hasPropertyType<float>(roughnessProperty))
		{
			bCompressedPBR = false;
			metallic_float = vertices.getProperty<float>(metallicProperty);
			roughness_float = vertices.getProperty<float>(roughnessProperty);
		}
		else if (vertices.hasPropertyType<uint8_t>(metallicProperty) && vertices.hasPropertyType<uint8_t>(roughnessProperty))
		{
			bCompressedPBR = true;
			metallic_uchar = vertices.getProperty<uint8_t>(metallicProperty);
			roughness_uchar = vertices.getProperty<uint8_t>(roughnessProperty);
		}
		else
		{
			UE_LOG(LogGSplatEditor, Warning, TEXT("Splat contained metallic/roughness that were not either both float or both 8bit uint."))
				Splats.bHasMetallicRoughness = false;
		}
	}

	auto& positions = Splats.Positions;
	auto& scales = Splats.Scales;
	auto& orientations = Splats.Orientations;
	auto& sho = Splats.ZeroOrderHarmonicsCoefficientsAndOpacities;

	auto& normals = Splats.Normals;
	auto& metallicRoughness = Splats.MetallicRoughness;

	for (int i = 0; i < vertices.count; i++)
	{
		float ScaleFactor = ImportData.ScaleFactor;
		positions[i] = SwizzleVector(x[i], y[i], z[i], ImportData.Swizzle) * ScaleFactor;

		if (bHasZeroOrderSH)
		{
			if (ImportData.bBaseColorIsRGB)
			{
				sho[i].X = dc_x[i];
				sho[i].Y = dc_y[i];
				sho[i].Z = dc_z[i];
			}
			else
			{
				// * 0.282095 + 0.5 to RGB
				sho[i].X = dc_x[i] * 0.28209479177387814f + 0.5f;
				sho[i].Y = dc_y[i] * 0.28209479177387814f + 0.5f;
				sho[i].Z = dc_z[i] * 0.28209479177387814f + 0.5f;
			}	
		}
		else
		{
			auto UCharToFloat = [](uint8_t x)
				{
					// Convert to normalized float
					float f = static_cast<float>(x) / 255.0f;
					//return (f - 0.5f) / 0.28209479177387814f;
					return f;
				};
			sho[i].X = UCharToFloat(red[i]);
			sho[i].Y = UCharToFloat(green[i]);
			sho[i].Z = UCharToFloat(blue[i]);
		}

		if (ImportData.bApplyGammaCorrection)
		{
			sho[i].X = FMath::Pow(sho[i].X, 2.2f);
			sho[i].Y = FMath::Pow(sho[i].Y, 2.2f);
			sho[i].Z = FMath::Pow(sho[i].Z, 2.2f);
		}

		sho[i].X = FMath::Max(sho[i].X, 0.0f);
		sho[i].Y = FMath::Max(sho[i].Y, 0.0f);
		sho[i].Z = FMath::Max(sho[i].Z, 0.0f);

		if (bCompressedOpacity)
		{
			sho[i].W = static_cast<float>(opacity_uchar[i]) / 255.0f;
		}
		else
		{
			float Opacity = opacity_float[i];
			sho[i].W = ImportData.bOpacityAsAlpha ? Opacity : 1.0f / (1.0f + FMath::Exp(-Opacity));
		}

		scales[i] = SwizzleVectorAbs(
			FMath::Exp(scale0[i]),
			FMath::Exp(scale1[i]),
			FMath::Exp(scale2[i]),
			ImportData.Swizzle);


		FVector4f SwizzledRot = SwizzleQuaternion(rot1[i], rot2[i], rot3[i], rot0[i], ImportData.Swizzle);
		orientations[i].X = SwizzledRot.X;
		orientations[i].Y = SwizzledRot.Y;
		orientations[i].Z = SwizzledRot.Z;
		orientations[i].W = SwizzledRot.W;
		orientations[i].Normalize();

		if (Splats.bHasNormals)
		{
			if (OctaEncodedNormals)
			{
				FVector2f f{
					static_cast<float>(octa_nx[i]) / 255.0f,
					static_cast<float>(octa_ny[i]) / 255.0f
				};

				// Ported from HLSL from:
				// https://knarkowicz.wordpress.com/2014/04/16/octahedron-normal-vector-encoding/
				f = f * 2.0f - 1.0f;
				FVector3f n{ f.X, f.Y, 1.0f - FMath::Abs(f.X) - FMath::Abs(f.Y) };
				float t = FMath::Clamp(-n.Z, 0.0f, 1.0f);
				n.X += n.X >= 0.0 ? -t : t;
				n.Y += n.Y >= 0.0 ? -t : t;

				normals[i] = SwizzleVector(n, ImportData.Swizzle);
			}
			else
			{
				normals[i] = SwizzleVector(nx[i], ny[i], nz[i], ImportData.Swizzle);
			}

			normals[i].Normalize();
		}

		if (ImportData.bHasMetallicRoughness)
		{
			if (bCompressedPBR)
			{
				metallicRoughness[i].X = static_cast<float>(metallic_uchar[i]) / 255.0f;
				metallicRoughness[i].Y = static_cast<float>(roughness_uchar[i]) / 255.0f;
			}
			else
			{
				metallicRoughness[i].X = metallic_float[i];
				metallicRoughness[i].Y = roughness_float[i];
			}
		}
		else if (ImportData.bPopulateMRWithDefault)
		{
			metallicRoughness[i].X = ImportData.MetallicDefaultValue;
			metallicRoughness[i].Y = ImportData.RoughnessDefaultValue;
		}
	}

	Splats.SplatCount = vertices.count;

	Splats.RecalculateBounds();

	return true;
}


// ---------------------------------------------------------------------------
// SOG import
// ---------------------------------------------------------------------------

namespace
{
	/**
	 * SOG carries no normals. Because a Gaussian splat is an oriented ellipsoid,
	 * the thinnest axis of that ellipsoid is a usable surface normal estimate for
	 * splats that were trained on a surface. The sign is disambiguated by pushing
	 * the normal away from the model centroid, which is right for the common case
	 * of closed-ish captured scenes and is at least consistent for the rest.
	 *
	 * This is an approximation: it enables relighting for compressed splats but
	 * will not match normals baked by a relightable training pipeline (GS-IR).
	 */
	void EstimateNormalsFromSplatShape(
		const TArray<FVector3f>& Positions,
		const TArray<FVector3f>& Scales,
		const TArray<FQuat4f>& Orientations,
		TArray<FVector3f>& OutNormals)
	{
		const int32 Num = Positions.Num();
		OutNormals.SetNumUninitialized(Num);
		if (Num == 0)
		{
			return;
		}

		FVector3d Centroid = FVector3d::ZeroVector;
		for (const FVector3f& Position : Positions)
		{
			Centroid += FVector3d(Position);
		}
		Centroid /= static_cast<double>(Num);

		ParallelFor(Num, [&](int32 Index)
		{
			const FVector3f& Scale = Scales[Index];

			// Local axis with the smallest extent.
			FVector3f LocalAxis = FVector3f::UpVector;
			if (Scale.X <= Scale.Y && Scale.X <= Scale.Z)
			{
				LocalAxis = FVector3f(1.0f, 0.0f, 0.0f);
			}
			else if (Scale.Y <= Scale.Z)
			{
				LocalAxis = FVector3f(0.0f, 1.0f, 0.0f);
			}

			FVector3f Normal = Orientations[Index].RotateVector(LocalAxis).GetSafeNormal();
			if (Normal.IsNearlyZero())
			{
				Normal = FVector3f::UpVector;
			}

			const FVector3f Outward = (Positions[Index] - FVector3f(Centroid)).GetSafeNormal();
			if (FVector3f::DotProduct(Normal, Outward) < 0.0f)
			{
				Normal = -Normal;
			}

			OutNormals[Index] = Normal;
		});
	}
}

bool GSplatImporter::ParseSog(const FString& Filename, UCSGaussianSplatImportData& ImportData)
{
	FSogMeta Meta;
	FString Error;
	if (!SplatRendererSog::ReadMeta(Filename, Meta, Error))
	{
		UE_LOG(LogGSplatEditor, Error, TEXT("Failed to read SOG metadata: %s"), *Error);
		return false;
	}

	ImportData.NumSplats = static_cast<int32>(Meta.Count);
	ImportData.bIsSog = true;
	ImportData.SogVersion = Meta.Version;

	// SOG never carries normals or material properties, and its base colour is
	// stored as gamma space RGB rather than SH coefficients. These are facts
	// about the format, so they are always (re)applied.
	ImportData.bHasNormals = false;
	ImportData.bHasHighOrderSH = false;
	ImportData.bHasMetallicRoughness = false;

	ImportData.bImportNormals = false;
	ImportData.bImportHighOrderSH = false;
	ImportData.bImportMetallicRoughness = false;

	ImportData.bBaseColorIsRGB = true;
	ImportData.bApplyGammaCorrection = true;
	ImportData.bOpacityAsAlpha = true;

	// User choices (bEstimateNormals, bPopulateMRWithDefault, scale factor,
	// swizzle, material defaults) are deliberately left untouched so that
	// reimporting an asset keeps the settings made in the import dialog.

	UE_LOG(LogGSplatEditor, Log, TEXT("Parsed SOG v%d with %lld splats (%d SH bands present, not imported)"),
		Meta.Version, Meta.Count, Meta.SHBands);
	return true;
}

bool GSplatImporter::ImportSog(const UCSGaussianSplatImportData& ImportData, const FString& Filename, FGaussianSplatData& Splats)
{
	FSogMeta Meta;
	FString Error;
	if (!SplatRendererSog::ReadMeta(Filename, Meta, Error))
	{
		UE_LOG(LogGSplatEditor, Error, TEXT("Failed to read SOG metadata: %s"), *Error);
		return false;
	}

	FSogSplatArrays Arrays;
	if (!SplatRendererSog::ReadSplats(Filename, Meta, Arrays, Error))
	{
		UE_LOG(LogGSplatEditor, Error, TEXT("Failed to import SOG: %s"), *Error);
		return false;
	}

	const int32 NumSplats = Arrays.Positions.Num();
	if (NumSplats == 0)
	{
		UE_LOG(LogGSplatEditor, Error, TEXT("SOG contained no splats."));
		return false;
	}

	const bool bEstimateNormals = ImportData.bEstimateNormals;
	const bool bMaterialDefaults = ImportData.bPopulateMRWithDefault || bEstimateNormals;

	// Optional fields must be declared before Resize so the arrays are allocated.
	Splats.bHasNormals = bEstimateNormals;
	Splats.bHasHighOrderSH = false;
	Splats.bHasMetallicRoughness = bMaterialDefaults;

	Splats.Resize(static_cast<uint32>(NumSplats));

	const float ScaleFactor = ImportData.ScaleFactor;
	const bool bSRGBToLinear = ImportData.bApplyGammaCorrection;

	for (int32 i = 0; i < NumSplats; ++i)
	{
		const FVector3f& SourcePosition = Arrays.Positions[i];
		Splats.Positions[i] = SwizzleVector(SourcePosition, ImportData.Swizzle) * ScaleFactor;

		// SOG scales are already linear (the codebook stores log space, decoded by
		// the reader), so no exponential is applied here.
		Splats.Scales[i] = SwizzleVectorAbs(Arrays.Scales[i].X, Arrays.Scales[i].Y, Arrays.Scales[i].Z, ImportData.Swizzle) * ScaleFactor;

		const FQuat4f& SourceOrientation = Arrays.Orientations[i];
		const FVector4f SwizzledRotation = SwizzleQuaternion(
			SourceOrientation.X, SourceOrientation.Y, SourceOrientation.Z, SourceOrientation.W, ImportData.Swizzle);

		FQuat4f Orientation(SwizzledRotation.X, SwizzledRotation.Y, SwizzledRotation.Z, SwizzledRotation.W);
		Orientation.Normalize();
		Splats.Orientations[i] = Orientation;

		const FVector4f& ColorOpacity = Arrays.ColorsAndOpacities[i];
		FVector4f& Target = Splats.ZeroOrderHarmonicsCoefficientsAndOpacities[i];

		if (bSRGBToLinear)
		{
			Target.X = FMath::Pow(FMath::Max(ColorOpacity.X, 0.0f), 2.2f);
			Target.Y = FMath::Pow(FMath::Max(ColorOpacity.Y, 0.0f), 2.2f);
			Target.Z = FMath::Pow(FMath::Max(ColorOpacity.Z, 0.0f), 2.2f);
		}
		else
		{
			Target.X = ColorOpacity.X;
			Target.Y = ColorOpacity.Y;
			Target.Z = ColorOpacity.Z;
		}

		// SOG opacity is already linear. v3 allows values above 1 (saturated
		// gaussians); the renderer composites with alpha, so clamp to [0, 1].
		Target.W = FMath::Clamp(ColorOpacity.W, 0.0f, 1.0f);

		if (bMaterialDefaults)
		{
			Splats.MetallicRoughness[i] = FVector2f(ImportData.MetallicDefaultValue, ImportData.RoughnessDefaultValue);
		}
	}

	if (bEstimateNormals)
	{
		EstimateNormalsFromSplatShape(Splats.Positions, Splats.Scales, Splats.Orientations, Splats.Normals);
	}

	Splats.SplatCount = static_cast<uint32>(NumSplats);
	Splats.RecalculateBounds();

	UE_LOG(LogGSplatEditor, Log, TEXT("Imported %d splats from SOG (relighting %s)"),
		NumSplats, Splats.SupportsRelighting() ? TEXT("enabled") : TEXT("disabled"));
	return true;
}


// ---------------------------------------------------------------------------
// Unified entry points
// ---------------------------------------------------------------------------

namespace
{
	/** Applies the import options (swizzle, unit scale, gamma, opacity) to splat
	 *  data that a compressed format reader produced in source space. */
	void ApplySourceTransform(const UCSGaussianSplatImportData& ImportData, FGaussianSplatData& Splats)
	{
		const int32 Count = static_cast<int32>(Splats.SplatCount);
		const float ScaleFactor = ImportData.ScaleFactor;
		const bool bGammaCorrect = ImportData.bApplyGammaCorrection;

		for (int32 Index = 0; Index < Count; ++Index)
		{
			const FVector3f& Position = Splats.Positions[Index];
			Splats.Positions[Index] = SwizzleVector(Position.X, Position.Y, Position.Z, ImportData.Swizzle) * ScaleFactor;

			const FVector3f& Scale = Splats.Scales[Index];
			Splats.Scales[Index] = SwizzleVectorAbs(Scale.X, Scale.Y, Scale.Z, ImportData.Swizzle) * ScaleFactor;

			const FQuat4f& Rotation = Splats.Orientations[Index];
			const FVector4f Swizzled = SwizzleQuaternion(Rotation.X, Rotation.Y, Rotation.Z, Rotation.W, ImportData.Swizzle);
			FQuat4f Oriented(Swizzled.X, Swizzled.Y, Swizzled.Z, Swizzled.W);
			Oriented.Normalize();
			Splats.Orientations[Index] = Oriented;

			FVector4f& Color = Splats.ZeroOrderHarmonicsCoefficientsAndOpacities[Index];
			if (bGammaCorrect)
			{
				Color.X = FMath::Pow(FMath::Max(Color.X, 0.0f), 2.2f);
				Color.Y = FMath::Pow(FMath::Max(Color.Y, 0.0f), 2.2f);
				Color.Z = FMath::Pow(FMath::Max(Color.Z, 0.0f), 2.2f);
			}
			else
			{
				Color.X = FMath::Max(Color.X, 0.0f);
				Color.Y = FMath::Max(Color.Y, 0.0f);
				Color.Z = FMath::Max(Color.Z, 0.0f);
			}
			Color.W = FMath::Clamp(Color.W, 0.0f, 1.0f);
		}
	}

	/** Fills the optional channels the dialog asked for. Runs after the source
	 *  transform so the estimated normals are in the same space as the splats. */
	void ApplyOptionalChannels(const UCSGaussianSplatImportData& ImportData, FGaussianSplatData& Splats)
	{
		const int32 Count = static_cast<int32>(Splats.SplatCount);

		if (ImportData.bPopulateMRWithDefault)
		{
			Splats.bHasMetallicRoughness = true;
			Splats.MetallicRoughness.Init(
				FVector2f(ImportData.MetallicDefaultValue, ImportData.RoughnessDefaultValue), Count);
		}

		if (ImportData.bEstimateNormals)
		{
			Splats.bHasNormals = true;
			EstimateNormalsFromSplatShape(Splats.Positions, Splats.Scales, Splats.Orientations, Splats.Normals);
		}
	}

	/** Flags shared by every format that stores plain RGB rather than PLY SH. */
	void MarkRgbSource(UCSGaussianSplatImportData& ImportData, int32 NumSplats)
	{
		ImportData.NumSplats = NumSplats;
		ImportData.bHasNormals = false;
		ImportData.bImportNormals = false;
		ImportData.bHasHighOrderSH = false;
		ImportData.bImportHighOrderSH = false;
		ImportData.bHasMetallicRoughness = false;
		ImportData.bImportMetallicRoughness = false;
		ImportData.bBaseColorIsRGB = true;
		ImportData.bApplyGammaCorrection = false;
		ImportData.bOpacityAsAlpha = true;
	}
}

GSplatImporter::EFormat GSplatImporter::DetectFormat(const FString& Filename)
{
	const FString Extension = FPaths::GetExtension(Filename).ToLower();

	if (Extension == TEXT("ply")) { return EFormat::Ply; }
	if (Extension == TEXT("sog")) { return EFormat::Sog; }
	if (Extension == TEXT("spz")) { return EFormat::Spz; }
	if (Extension == TEXT("ksplat")) { return EFormat::Ksplat; }
	if (Extension == TEXT("lcc") || Extension == TEXT("lcc2")) { return EFormat::Lcc; }
	if (Extension == TEXT("ssproj")) { return EFormat::Ssproj; }

	return EFormat::Unknown;
}

bool GSplatImporter::IsSupportedFormat(const FString& Filename)
{
	return DetectFormat(Filename) != EFormat::Unknown;
}

bool GSplatImporter::ParseAny(const FString& Filename, UCSGaussianSplatImportData& ImportData, happly::PLYData** OutPlyData)
{
	switch (DetectFormat(Filename))
	{
	case EFormat::Ply:
		return ParsePly(Filename, ImportData, OutPlyData);

	case EFormat::Sog:
		return ParseSog(Filename, ImportData);

	case EFormat::Spz:
	{
		// The header sits at the start of the gzip stream; inflate just that.
		TArray<uint8> Bytes;
		TArray<uint8> Header;
		FString Error;

		if (!SplatFormats::LoadFileBytes(Filename, Bytes, Error))
		{
			UE_LOG(LogGSplatEditor, Error, TEXT("%s"), *Error);
			return false;
		}

		const bool bGzip = Bytes.Num() > 2 && Bytes[0] == 0x1F && Bytes[1] == 0x8B;
		if (!bGzip)
		{
			UE_LOG(LogGSplatEditor, Error,
				TEXT("%s is not a gzip compressed SPZ file. Version 4 (ZSTD) streams are not supported yet."), *Filename);
			return false;
		}

		if (!SplatFormats::GunzipPrefix(Bytes.GetData(), Bytes.Num(), 16, Header, Error))
		{
			UE_LOG(LogGSplatEditor, Error, TEXT("Failed to read the SPZ header: %s"), *Error);
			return false;
		}

		const SplatFormats::FByteReader Reader(Header.GetData(), Header.Num());
		if (Reader.ReadU32(0) != 0x5053474E)
		{
			UE_LOG(LogGSplatEditor, Error, TEXT("%s is missing the SPZ magic."), *Filename);
			return false;
		}

		const int32 NumSplats = static_cast<int32>(Reader.ReadU32(8));
		const int32 ShDegree = Reader.ReadU8(12);

		MarkRgbSource(ImportData, NumSplats);
		ImportData.bHasHighOrderSH = ShDegree > 0;
		ImportData.bIsSog = false;
		ImportData.SogVersion = 0;

		UE_LOG(LogGSplatEditor, Log, TEXT("Parsed SPZ with %d splats (SH degree %d, not imported)"), NumSplats, ShDegree);
		return true;
	}

	case EFormat::Ksplat:
	{
		TArray<uint8> Bytes;
		FString Error;
		if (!SplatFormats::LoadFileBytes(Filename, Bytes, Error))
		{
			UE_LOG(LogGSplatEditor, Error, TEXT("%s"), *Error);
			return false;
		}

		const SplatFormats::FByteReader Reader(Bytes.GetData(), Bytes.Num());
		if (Reader.GetSize() < 4096)
		{
			UE_LOG(LogGSplatEditor, Error, TEXT("%s is too small to be a .ksplat file."), *Filename);
			return false;
		}

		MarkRgbSource(ImportData, static_cast<int32>(Reader.ReadU32(16)));
		ImportData.bIsSog = false;
		ImportData.SogVersion = 0;

		UE_LOG(LogGSplatEditor, Log, TEXT("Parsed KSPLAT with %d splats (compression mode %d)"),
			ImportData.NumSplats, Reader.ReadU16(20));
		return true;
	}

	case EFormat::Lcc:
	{
		const FString Folder = FPaths::GetPath(Filename);
		FString MetaPath = Filename;
		if (!FPaths::FileExists(MetaPath))
		{
			MetaPath = FPaths::Combine(Folder, TEXT("meta.lcc"));
		}

		TSharedPtr<FJsonObject> Root;
		FString Error;
		if (!SplatFormats::LoadJsonFile(MetaPath, Root, Error))
		{
			UE_LOG(LogGSplatEditor, Error, TEXT("%s"), *Error);
			return false;
		}

		int32 TotalLevels = 1;
		if (!Root->TryGetNumberField(TEXT("totalLevel"), TotalLevels))
		{
			Root->TryGetNumberField(TEXT("totalLevels"), TotalLevels);
		}

		const TArray<TSharedPtr<FJsonValue>>* LevelSplats = nullptr;
		int32 FinestCount = 0;

		if (Root->TryGetArrayField(TEXT("splats"), LevelSplats) && LevelSplats && LevelSplats->Num() > 0)
		{
			FinestCount = static_cast<int32>((*LevelSplats)[0]->AsNumber());
		}
		else if (Root->TryGetArrayField(TEXT("lodSplats"), LevelSplats) && LevelSplats && LevelSplats->Num() > 0)
		{
			FinestCount = static_cast<int32>((*LevelSplats)[0]->AsNumber());
		}

		MarkRgbSource(ImportData, FinestCount);
		ImportData.bIsSog = false;
		ImportData.SogVersion = 0;

		UE_LOG(LogGSplatEditor, Log, TEXT("Parsed LCC bundle with %d LOD levels (%d splats at the finest)"),
			FMath::Max(TotalLevels, 1), FinestCount);
		return true;
	}

	case EFormat::Ssproj:
	{
		int32 ResourceCount = 0;
		FString Error;
		if (!SplatFormats::PeekSsproj(Filename, ResourceCount, Error))
		{
			UE_LOG(LogGSplatEditor, Error, TEXT("%s"), *Error);
			return false;
		}

		// The resource itself is a PLY, so keep PLY semantics: colour may come
		// from SH and opacity is a logit until ImportPly converts it.
		MarkRgbSource(ImportData, 0);
		ImportData.bBaseColorIsRGB = false;
		ImportData.bOpacityAsAlpha = false;
		ImportData.bIsSog = false;
		ImportData.SogVersion = 0;

		UE_LOG(LogGSplatEditor, Log, TEXT("Parsed SuperSplat project with %d resources"), ResourceCount);
		return true;
	}

	default:
		UE_LOG(LogGSplatEditor, Error, TEXT("Unsupported splat file: %s"), *Filename);
		return false;
	}
}

bool GSplatImporter::ImportAny(const UCSGaussianSplatImportData& ImportData, const FString& Filename, happly::PLYData* PlyData, FGaussianSplatData& Splats)
{
	const EFormat Format = DetectFormat(Filename);
	FString Error;

	// PLY and SOG have their own well tested paths (SH handling, WebP decode).
	if (Format == EFormat::Ply)
	{
		if (!ImportPly(ImportData, PlyData, Splats))
		{
			return false;
		}
		ApplyOptionalChannels(ImportData, Splats);
		return true;
	}

	if (Format == EFormat::Sog)
	{
		if (!ImportSog(ImportData, Filename, Splats))
		{
			return false;
		}
		ApplyOptionalChannels(ImportData, Splats);
		return true;
	}

	if (Format == EFormat::Spz)
	{
		if (!SplatFormats::ReadSpz(Filename, Splats, Error))
		{
			UE_LOG(LogGSplatEditor, Error, TEXT("SPZ import failed: %s"), *Error);
			return false;
		}
	}
	else if (Format == EFormat::Ksplat)
	{
		if (!SplatFormats::ReadKsplat(Filename, Splats, Error))
		{
			UE_LOG(LogGSplatEditor, Error, TEXT("KSPLAT import failed: %s"), *Error);
			return false;
		}
	}
	else if (Format == EFormat::Lcc)
	{
		SplatFormats::FLccOptions Options;
		Options.RequestedLod = ImportData.LccLod;
		Options.MaxSplats = ImportData.LccMaxSplats;

		SplatFormats::FLccResult Info;
		if (!SplatFormats::ReadLcc(Filename, Options, Info, Splats, Error))
		{
			UE_LOG(LogGSplatEditor, Error, TEXT("LCC import failed: %s"), *Error);
			return false;
		}

		UE_LOG(LogGSplatEditor, Log, TEXT("LCC level %d of %d selected (%d splats)"),
			Info.Level, Info.LevelCount, Splats.SplatCount);
	}
	else if (Format == EFormat::Ssproj)
	{
		FString ExtractedPath;
		int32 ResourceCount = 0;
		if (!SplatFormats::ExtractSsprojResource(Filename, ImportData.SsprojIndex, ExtractedPath, ResourceCount, Error))
		{
			UE_LOG(LogGSplatEditor, Error, TEXT("SuperSplat project import failed: %s"), *Error);
			return false;
		}

		// The resource is a regular PLY, so reuse the PLY importer end to end.
		// ImportData is a UObject and cannot be copied, so parsing uses a scratch one.
		UCSGaussianSplatImportData* ResourceOptions = NewObject<UCSGaussianSplatImportData>();
		ResourceOptions->AddToRoot();

		happly::PLYData* ResourceData = nullptr;
		const bool bParsed = ParsePly(ExtractedPath, *ResourceOptions, &ResourceData);
		ResourceOptions->RemoveFromRoot();
		const bool bImported = bParsed && ImportPly(ImportData, ResourceData, Splats);

		delete ResourceData;
		IFileManager::Get().Delete(*ExtractedPath, /*RequireExists*/ false, /*EvenReadOnly*/ true);

		if (!bImported)
		{
			UE_LOG(LogGSplatEditor, Error, TEXT("Failed to import the splat resource inside '%s'."), *Filename);
			return false;
		}

		ApplyOptionalChannels(ImportData, Splats);
		return true;
	}
	else
	{
		UE_LOG(LogGSplatEditor, Error, TEXT("Unsupported splat file: %s"), *Filename);
		return false;
	}

	ApplySourceTransform(ImportData, Splats);
	ApplyOptionalChannels(ImportData, Splats);
	Splats.RecalculateBounds();

	UE_LOG(LogGSplatEditor, Log, TEXT("Imported %u splats from '%s' (relighting %s)"),
		Splats.SplatCount, *FPaths::GetCleanFilename(Filename),
		Splats.SupportsRelighting() ? TEXT("enabled") : TEXT("disabled"));

	return true;
}

#endif
