// Copyright (c) 2026 Splat Renderer contributors.
// SPDX-License-Identifier: MIT
//
// WebPLite - a small, dependency free, lossless-only WebP (VP8L) decoder.
//
// SOG bundles store every property image as *lossless* WebP, so only the VP8L
// bitstream and the RIFF container around it are needed. Keeping this decoder in
// tree means the plugin has no third party image dependency, and this exact
// source file can be compiled by a standalone harness (see Tools/WebPLiteTest).

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace WebPLite
{
	/** Decoded image. Pixels are 0xAARRGGBB, row major, top-left origin. */
	struct FImage
	{
		int32_t Width = 0;
		int32_t Height = 0;
		std::vector<uint32_t> Pixels;
	};

	/**
	 * Decodes a still WebP image. Only lossless (VP8L) payloads are supported,
	 * which is the format SOG mandates for its property images.
	 *
	 * @param Data		File bytes.
	 * @param Size		Size of Data in bytes.
	 * @param OutImage	Decoded pixels on success.
	 * @param OutError	Optional, human readable failure reason.
	 */
	bool Decode(const uint8_t* Data, size_t Size, FImage& OutImage, std::string* OutError = nullptr);

	/** Reads image dimensions without decoding pixel data. */
	bool ReadSize(const uint8_t* Data, size_t Size, int32_t& OutWidth, int32_t& OutHeight,
		std::string* OutError = nullptr);
}
