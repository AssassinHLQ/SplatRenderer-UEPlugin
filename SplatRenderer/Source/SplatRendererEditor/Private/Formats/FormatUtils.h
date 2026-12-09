// Copyright (c) 2026 Splat Renderer contributors.
// SPDX-License-Identifier: MIT
//
// Small helpers shared by the compressed splat format readers.

#pragma once

#include "CoreMinimal.h"

#if WITH_EDITOR

namespace SplatFormats
{
	/**
	 * Bounds checked little endian reader. Out of range reads return zero rather
	 * than trapping, so a truncated file produces a decode error instead of a
	 * crash. Callers that need certainty check IsInRange first.
	 */
	class FByteReader
	{
	public:
		FByteReader() = default;
		FByteReader(const uint8* InData, int64 InSize)
			: Data(InData)
			, Size(InSize)
		{
		}

		const uint8* GetData() const { return Data; }
		int64 GetSize() const { return Size; }
		bool IsValid() const { return Data != nullptr && Size > 0; }
		bool IsInRange(int64 Offset, int64 Length) const { return Offset >= 0 && Length >= 0 && Offset + Length <= Size; }

		uint8 ReadU8(int64 Offset) const
		{
			return IsInRange(Offset, 1) ? Data[Offset] : 0;
		}

		uint16 ReadU16(int64 Offset) const
		{
			if (!IsInRange(Offset, 2)) { return 0; }
			return static_cast<uint16>(Data[Offset]) | (static_cast<uint16>(Data[Offset + 1]) << 8);
		}

		uint32 ReadU32(int64 Offset) const
		{
			if (!IsInRange(Offset, 4)) { return 0; }
			return static_cast<uint32>(Data[Offset])
				| (static_cast<uint32>(Data[Offset + 1]) << 8)
				| (static_cast<uint32>(Data[Offset + 2]) << 16)
				| (static_cast<uint32>(Data[Offset + 3]) << 24);
		}

		int32 ReadI32(int64 Offset) const { return static_cast<int32>(ReadU32(Offset)); }
		int16 ReadI16(int64 Offset) const { return static_cast<int16>(ReadU16(Offset)); }

		uint64 ReadU64(int64 Offset) const
		{
			return static_cast<uint64>(ReadU32(Offset)) | (static_cast<uint64>(ReadU32(Offset + 4)) << 32);
		}

		float ReadF32(int64 Offset) const
		{
			const uint32 Bits = ReadU32(Offset);
			float Value;
			FMemory::Memcpy(&Value, &Bits, sizeof(Value));
			return Value;
		}

		/** Signed 24 bit little endian, sign extended. */
		int32 ReadI24(int64 Offset) const
		{
			if (!IsInRange(Offset, 3)) { return 0; }
			int32 Value = static_cast<int32>(Data[Offset])
				| (static_cast<int32>(Data[Offset + 1]) << 8)
				| (static_cast<int32>(Data[Offset + 2]) << 16);
			if (Value & 0x800000)
			{
				Value |= ~0xFFFFFF;
			}
			return Value;
		}

		uint16 ReadU16At(const uint8* Base, int64 Offset) const
		{
			if (!IsInRange(Offset, 2)) { return 0; }
			return static_cast<uint16>(Base[Offset]) | (static_cast<uint16>(Base[Offset + 1]) << 8);
		}

	private:
		const uint8* Data = nullptr;
		int64 Size = 0;
	};

	/** Halves 16 bit floats; UE's FFloat16 does the conversion. */
	float HalfToFloat(uint16 Half);

	/** gzip (RFC 1952) decompression, used by SPZ v2/v3. */
	bool GunzipBuffer(const uint8* Src, int64 SrcSize, TArray<uint8>& Out, FString& OutError);

	/** Decompresses at most MaxBytes of a gzip stream (used to peek at headers). */
	bool GunzipPrefix(const uint8* Src, int64 SrcSize, int64 MaxBytes, TArray<uint8>& Out, FString& OutError);

	/** Raw deflate (RFC 1951) decompression, used by zip entries. */
	bool InflateRaw(const uint8* Src, int64 SrcSize, int64 UncompressedSize, TArray<uint8>& Out, FString& OutError);

	bool LoadFileBytes(const FString& Path, TArray<uint8>& Out, FString& OutError);
	bool LoadJsonFile(const FString& Path, TSharedPtr<class FJsonObject>& OutObject, FString& OutError);

	/** Shared constant for converting a DC spherical harmonic to a colour. */
	inline constexpr float SH_C0 = 0.28209479177387814f;
}

#endif // WITH_EDITOR
