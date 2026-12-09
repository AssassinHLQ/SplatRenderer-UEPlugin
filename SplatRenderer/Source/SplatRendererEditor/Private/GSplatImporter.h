#pragma once

class UCSGaussianSplatImportData;
struct FGaussianSplatData;


namespace happly
{
	class PLYData;
}


namespace GSplatImporter
{
	enum class EFormat : uint8
	{
		Unknown,
		Ply,
		Sog,
		Spz,
		Ksplat,
		Lcc,
		Ssproj,
	};

	/** Picks the reader from the file extension. */
	EFormat DetectFormat(const FString& Filename);
	bool IsSupportedFormat(const FString& Filename);

	/**
	 * Reads just enough of the file to drive the import dialog. OutPlyData is
	 * only allocated for PLY sources and must be deleted by the caller.
	 */
	bool ParseAny(const FString& Filename, UCSGaussianSplatImportData& ImportData, happly::PLYData** OutPlyData);

	/** Runs the full import using the options already stored on ImportData. */
	bool ImportAny(const UCSGaussianSplatImportData& ImportData, const FString& Filename, happly::PLYData* PlyData, FGaussianSplatData& Splats);

	// Will allocate ply data - please delete yourself later
	bool ParsePly(const FString& Filename, UCSGaussianSplatImportData& ImportData, happly::PLYData** OutPlyData);
	bool ImportPly(const UCSGaussianSplatImportData& ImportData, happly::PLYData* PlyData, FGaussianSplatData& Splats);

	// SOG bundles (meta.json + lossless WebP property images, .sog zip or folder).
	// ParseSog only reads the manifest so the import dialog can show options.
	bool ParseSog(const FString& Filename, UCSGaussianSplatImportData& ImportData);
	bool ImportSog(const UCSGaussianSplatImportData& ImportData, const FString& Filename, FGaussianSplatData& Splats);
};
