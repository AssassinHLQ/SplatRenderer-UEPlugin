// Copyright (c) 2026 Splat Renderer contributors.
// SPDX-License-Identifier: MIT
//
// Implementation notes
// --------------------
// The decoder follows the VP8L bitstream definition (WebP lossless):
//   1. RIFF container -> find the "VP8L" chunk.
//   2. 5 bit header, then an optional chain of transforms.
//   3. Optional colour cache, then (optionally meta) Huffman codes.
//   4. LZ77 + Huffman coded pixel data.
//   5. Inverse transforms, applied in reverse order of declaration.
//
// The image is decoded into a single linear ARGB buffer. That matters for the
// predictor transform: the top-right neighbour of the last pixel in a row is
// read at index (pos - width + 1), which for the last column wraps onto the first
// pixel of the *current* row. Reference decoders index a linear row buffer the
// same way, so reproducing the wrap keeps us bit exact with libwebp.

#include "WebPLite.h"

#include <cstdlib>
#include <cstring>

namespace WebPLite
{
	namespace
	{
		// ------------------------------------------------------------------
		// Small helpers
		// ------------------------------------------------------------------

		inline int32_t SubSampleSize(int32_t Size, int32_t Bits)
		{
			return (Size + (1 << Bits) - 1) >> Bits;
		}

		inline uint32_t ReverseBits(uint32_t Value, int32_t NumBits)
		{
			uint32_t Result = 0;
			for (int32_t i = 0; i < NumBits; ++i)
			{
				Result = (Result << 1) | (Value & 1u);
				Value >>= 1;
			}
			return Result;
		}

		inline int32_t Clip255(int32_t Value)
		{
			if (Value < 0)
			{
				return 0;
			}
			return Value > 255 ? 255 : Value;
		}

		inline int32_t Div2(int32_t Value)
		{
			// C division truncates towards zero, which is what VP8L specifies.
			return Value >= 0 ? (Value >> 1) : -((-Value) >> 1);
		}

		inline uint32_t Average2(uint32_t A, uint32_t B)
		{
			const uint32_t AlphaGreen = (((A >> 8) & 0xff00ffu) + ((B >> 8) & 0xff00ffu)) >> 1;
			const uint32_t RedBlue = (((A & 0xff00ffu) + (B & 0xff00ffu)) >> 1) & 0xff00ffu;
			return (AlphaGreen << 8) | RedBlue;
		}

		inline uint32_t AddPixels(uint32_t A, uint32_t B)
		{
			const uint32_t C0 = ((A >> 24) + (B >> 24)) & 0xff;
			const uint32_t C1 = (((A >> 16) & 0xff) + ((B >> 16) & 0xff)) & 0xff;
			const uint32_t C2 = (((A >> 8) & 0xff) + ((B >> 8) & 0xff)) & 0xff;
			const uint32_t C3 = ((A & 0xff) + (B & 0xff)) & 0xff;
			return (C0 << 24) | (C1 << 16) | (C2 << 8) | C3;
		}

		// ------------------------------------------------------------------
		// Bit reader, LSB first
		// ------------------------------------------------------------------

		class FBitReader
		{
		public:
			FBitReader(const uint8_t* InData, size_t InSize)
				: Data(InData)
				, Size(InSize)
			{
			}

			bool ReadBits(int32_t NumBits, uint32_t& OutValue)
			{
				if (NumBits == 0)
				{
					OutValue = 0;
					return !bEos;
				}

				Refill();
				if (BitsAvailable < NumBits)
				{
					bEos = true;
					OutValue = 0;
					return false;
				}

				OutValue = static_cast<uint32_t>(Buffer & ((1ull << NumBits) - 1ull));
				Buffer >>= NumBits;
				BitsAvailable -= NumBits;
				return true;
			}

			/** Peeks up to 24 bits. Missing bits at end of stream read back as zero. */
			uint32_t PeekBits(int32_t NumBits)
			{
				Refill();
				return static_cast<uint32_t>(Buffer & ((1ull << NumBits) - 1ull));
			}

			void Consume(int32_t NumBits)
			{
				Buffer >>= NumBits;
				BitsAvailable -= NumBits;
				if (BitsAvailable < 0)
				{
					BitsAvailable = 0;
					bEos = true;
				}
			}

			bool IsEos() const { return bEos; }

		private:
			void Refill()
			{
				while (BitsAvailable <= 56 && BytePos < Size)
				{
					Buffer |= static_cast<uint64_t>(Data[BytePos++]) << BitsAvailable;
					BitsAvailable += 8;
				}
			}

			const uint8_t* Data = nullptr;
			size_t Size = 0;
			size_t BytePos = 0;
			uint64_t Buffer = 0;
			int32_t BitsAvailable = 0;
			bool bEos = false;
		};

		// ------------------------------------------------------------------
		// Huffman
		// ------------------------------------------------------------------

		class FHuffman
		{
		public:
			bool Build(const uint8_t* Lengths, int32_t NumSymbols)
			{
				Nodes.Reset();
				SingleSymbol = -1;
				std::memset(FastLen, 0, sizeof(FastLen));

				int32_t Counts[16] = { 0 };
				int32_t NumUsed = 0;
				int32_t LastSymbol = -1;
				for (int32_t i = 0; i < NumSymbols; ++i)
				{
					if (Lengths[i] > 15)
					{
						return false;
					}
					if (Lengths[i] > 0)
					{
						++Counts[Lengths[i]];
						++NumUsed;
						LastSymbol = i;
					}
				}

				if (NumUsed == 0)
				{
					return false;
				}
				if (NumUsed == 1)
				{
					// A single symbol code consumes no bits at all.
					SingleSymbol = LastSymbol;
					return true;
				}

				// Reject over-subscribed codes; incomplete ones are allowed and
				// simply fail if an unused pattern is encountered.
				int32_t Left = 1;
				for (int32_t Len = 1; Len <= 15; ++Len)
				{
					Left = (Left << 1) - Counts[Len];
					if (Left < 0)
					{
						return false;
					}
				}

				int32_t NextCode[16] = { 0 };
				int32_t Code = 0;
				for (int32_t Len = 1; Len <= 15; ++Len)
				{
					Code = (Code + Counts[Len - 1]) << 1;
					NextCode[Len] = Code;
				}

				for (int32_t Symbol = 0; Symbol < NumSymbols; ++Symbol)
				{
					const int32_t Len = Lengths[Symbol];
					if (Len == 0)
					{
						continue;
					}

					const uint32_t SymbolCode = static_cast<uint32_t>(NextCode[Len]++);

					// Insert into the bit tree, most significant bit first. Node
					// storage may reallocate while inserting, so child slots are
					// always written back through Node/BitValue.
					int32_t Node = 0;
					for (int32_t Bit = Len - 1; Bit >= 0; --Bit)
					{
						const int32_t BitValue = static_cast<int32_t>((SymbolCode >> Bit) & 1u);
						if (Bit == 0)
						{
							if (BitValue)
							{
								Nodes.Right[Node] = -2 - Symbol; // Leaf marker
							}
							else
							{
								Nodes.Left[Node] = -2 - Symbol;
							}
							break;
						}

						const int32_t Child = BitValue ? Nodes.Right[Node] : Nodes.Left[Node];
						if (Child == -1)
						{
							const int32_t NewNode = static_cast<int32_t>(Nodes.Left.size());
							Nodes.Left.push_back(-1);
							Nodes.Right.push_back(-1);
							if (BitValue)
							{
								Nodes.Right[Node] = NewNode;
							}
							else
							{
								Nodes.Left[Node] = NewNode;
							}
							Node = NewNode;
						}
						else if (Child >= 0)
						{
							Node = Child;
						}
						else
						{
							return false; // Prefix collision, invalid code.
						}
					}

					if (Len <= 8)
					{
						const uint32_t Reversed = ReverseBits(SymbolCode, Len);
						const int32_t Free = 1 << (8 - Len);
						for (int32_t Suffix = 0; Suffix < Free; ++Suffix)
						{
							const int32_t Index = static_cast<int32_t>(Reversed) + (Suffix << Len);
							FastSymbol[Index] = static_cast<uint16_t>(Symbol);
							FastLen[Index] = static_cast<uint8_t>(Len);
						}
					}
				}

				return true;
			}

			/** Builds a degenerate code with exactly one symbol, which consumes no bits. */
			void BuildSingle(int32_t Symbol)
			{
				Nodes.Reset();
				std::memset(FastLen, 0, sizeof(FastLen));
				SingleSymbol = Symbol;
			}

			int32_t Read(FBitReader& Reader) const
			{
				if (SingleSymbol >= 0)
				{
					return SingleSymbol;
				}

				const uint32_t Peek = Reader.PeekBits(8);
				if (FastLen[Peek] != 0)
				{
					Reader.Consume(FastLen[Peek]);
					return FastSymbol[Peek];
				}

				int32_t Node = 0;
				for (int32_t Depth = 0; Depth < 16; ++Depth)
				{
					uint32_t Bit = 0;
					if (!Reader.ReadBits(1, Bit))
					{
						return -1;
					}
					const int32_t Child = Bit ? Nodes.Right[Node] : Nodes.Left[Node];
					if (Child >= 0)
					{
						Node = Child;
						continue;
					}
					if (Child == -1)
					{
						return -1;
					}
					return -Child - 2;
				}
				return -1;
			}

		private:
			struct FNodes
			{
				std::vector<int32_t> Left;
				std::vector<int32_t> Right;

				FNodes()
				{
					Reset();
				}

				void Reset()
				{
					Left.assign(1, -1);
					Right.assign(1, -1);
				}
			};

			FNodes Nodes;
			uint16_t FastSymbol[256] = { 0 };
			uint8_t FastLen[256] = { 0 };
			int32_t SingleSymbol = -1;
		};

		// ------------------------------------------------------------------
		// Bitstream constants
		// ------------------------------------------------------------------

		enum class ETransformType : int32_t
		{
			Predictor = 0,
			CrossColor = 1,
			SubtractGreen = 2,
			ColorIndexing = 3,
		};

		struct FTransform
		{
			ETransformType Type = ETransformType::Predictor;
			int32_t Bits = 0;
			int32_t XSize = 0;
			int32_t YSize = 0;
			/** Transform image (block predictors, colour multipliers, palette). */
			std::vector<uint32_t> Data;
		};

		const uint8_t kCodeLengthCodeOrder[19] = {
			17, 18, 0, 1, 2, 3, 4, 5, 16, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15
		};

		/** Maps the 120 two dimensional distance codes to (yoffset, xoffset) pairs. */
		const uint8_t kCodeToPlane[120] = {
			0x18, 0x07, 0x17, 0x19, 0x28, 0x06, 0x27, 0x29, 0x16, 0x1a,
			0x26, 0x2a, 0x38, 0x05, 0x37, 0x39, 0x15, 0x1b, 0x36, 0x3a,
			0x25, 0x2b, 0x48, 0x04, 0x47, 0x49, 0x14, 0x1c, 0x35, 0x3b,
			0x46, 0x4a, 0x24, 0x2c, 0x58, 0x45, 0x4b, 0x34, 0x3c, 0x03,
			0x57, 0x59, 0x13, 0x1d, 0x56, 0x5a, 0x23, 0x2d, 0x44, 0x4c,
			0x55, 0x5b, 0x33, 0x3d, 0x68, 0x02, 0x67, 0x69, 0x12, 0x1e,
			0x66, 0x6a, 0x22, 0x2e, 0x54, 0x5c, 0x43, 0x4d, 0x65, 0x6b,
			0x32, 0x3e, 0x78, 0x01, 0x77, 0x79, 0x53, 0x5d, 0x11, 0x1f,
			0x64, 0x6c, 0x42, 0x4e, 0x76, 0x7a, 0x21, 0x2f, 0x75, 0x7b,
			0x31, 0x3f, 0x63, 0x6d, 0x52, 0x5e, 0x00, 0x74, 0x7c, 0x41,
			0x4f, 0x10, 0x20, 0x62, 0x6e, 0x30, 0x73, 0x7d, 0x51, 0x5f,
			0x40, 0x72, 0x7e, 0x61, 0x6f, 0x50, 0x71, 0x7f, 0x60, 0x70
		};

		inline int32_t PlaneCodeToDistance(int32_t XSize, int32_t PlaneCode)
		{
			constexpr int32_t kCodeToPlaneCodes = 120;
			if (PlaneCode > kCodeToPlaneCodes)
			{
				return PlaneCode - kCodeToPlaneCodes;
			}
			const int32_t DistCode = kCodeToPlane[PlaneCode - 1];
			const int32_t YOffset = DistCode >> 4;
			const int32_t XOffset = 8 - (DistCode & 0xf);
			const int32_t Dist = YOffset * XSize + XOffset;
			return Dist >= 1 ? Dist : 1;
		}

		/** Decodes a VP8L prefix coded value (used for both lengths and distances). */
		inline int32_t GetCopyValue(int32_t Symbol, FBitReader& Reader)
		{
			if (Symbol < 4)
			{
				return Symbol + 1;
			}
			const int32_t ExtraBits = (Symbol - 2) >> 1;
			const int32_t Offset = (2 + (Symbol & 1)) << ExtraBits;
			uint32_t Extra = 0;
			Reader.ReadBits(ExtraBits, Extra);
			return Offset + static_cast<int32_t>(Extra) + 1;
		}

		// ------------------------------------------------------------------
		// Predictors (transform type 0)
		// ------------------------------------------------------------------

		inline int32_t Sub3(int32_t A, int32_t B, int32_t C)
		{
			const int32_t PBC = B - C;
			const int32_t PCA = A - C;
			return std::abs(PBC) - std::abs(PCA);
		}

		inline uint32_t SelectPredictor(uint32_t A, uint32_t B, uint32_t C)
		{
			const int32_t Score =
				Sub3(static_cast<int32_t>(A >> 24), static_cast<int32_t>(B >> 24), static_cast<int32_t>(C >> 24)) +
				Sub3(static_cast<int32_t>((A >> 16) & 0xff), static_cast<int32_t>((B >> 16) & 0xff), static_cast<int32_t>((C >> 16) & 0xff)) +
				Sub3(static_cast<int32_t>((A >> 8) & 0xff), static_cast<int32_t>((B >> 8) & 0xff), static_cast<int32_t>((C >> 8) & 0xff)) +
				Sub3(static_cast<int32_t>(A & 0xff), static_cast<int32_t>(B & 0xff), static_cast<int32_t>(C & 0xff));
			return Score <= 0 ? A : B;
		}

		inline uint32_t ClampedAddSubtractFull(uint32_t C0, uint32_t C1, uint32_t C2)
		{
			const int32_t A = Clip255(static_cast<int32_t>(C0 >> 24) + static_cast<int32_t>(C1 >> 24) - static_cast<int32_t>(C2 >> 24));
			const int32_t R = Clip255(static_cast<int32_t>((C0 >> 16) & 0xff) + static_cast<int32_t>((C1 >> 16) & 0xff) - static_cast<int32_t>((C2 >> 16) & 0xff));
			const int32_t G = Clip255(static_cast<int32_t>((C0 >> 8) & 0xff) + static_cast<int32_t>((C1 >> 8) & 0xff) - static_cast<int32_t>((C2 >> 8) & 0xff));
			const int32_t B = Clip255(static_cast<int32_t>(C0 & 0xff) + static_cast<int32_t>(C1 & 0xff) - static_cast<int32_t>(C2 & 0xff));
			return (static_cast<uint32_t>(A) << 24) | (static_cast<uint32_t>(R) << 16) | (static_cast<uint32_t>(G) << 8) | static_cast<uint32_t>(B);
		}

		inline int32_t AddSubtractComponentHalf(int32_t A, int32_t B)
		{
			return Clip255(A + Div2(A - B));
		}

		/** Predictor mode 13: half of (average - top-left), clamped. */
		inline uint32_t ClampedAddSubtractHalf(uint32_t Ave, uint32_t C2)
		{
			const int32_t A = AddSubtractComponentHalf(static_cast<int32_t>(Ave >> 24), static_cast<int32_t>(C2 >> 24));
			const int32_t R = AddSubtractComponentHalf(static_cast<int32_t>((Ave >> 16) & 0xff), static_cast<int32_t>((C2 >> 16) & 0xff));
			const int32_t G = AddSubtractComponentHalf(static_cast<int32_t>((Ave >> 8) & 0xff), static_cast<int32_t>((C2 >> 8) & 0xff));
			const int32_t B = AddSubtractComponentHalf(static_cast<int32_t>(Ave & 0xff), static_cast<int32_t>(C2 & 0xff));
			return (static_cast<uint32_t>(A) << 24) | (static_cast<uint32_t>(R) << 16) | (static_cast<uint32_t>(G) << 8) | static_cast<uint32_t>(B);
		}

		inline uint32_t Predict(int32_t Mode, uint32_t L, uint32_t T, uint32_t TL, uint32_t TR)
		{
			switch (Mode)
			{
			case 0: return 0xff000000u;
			case 1: return L;
			case 2: return T;
			case 3: return TR;
			case 4: return TL;
			case 5: return Average2(L, TR);
			case 6: return Average2(L, TL);
			case 7: return Average2(L, T);
			case 8: return Average2(TL, T);
			case 9: return Average2(T, TR);
			case 10: return Average2(Average2(L, TL), Average2(T, TR));
			case 11: return SelectPredictor(L, T, TL);
			case 12: return ClampedAddSubtractFull(L, T, TL);
			case 13: return ClampedAddSubtractHalf(Average2(L, T), TL);
			default: return 0xff000000u;
			}
		}

		void InversePredictor(const FTransform& Transform, const uint32_t* Src, uint32_t* Dst, int32_t Width, int32_t Height)
		{
			std::memcpy(Dst, Src, static_cast<size_t>(Width) * Height * sizeof(uint32_t));

			// First row: black, then left.
			Dst[0] = AddPixels(Dst[0], 0xff000000u);
			for (int32_t X = 1; X < Width; ++X)
			{
				Dst[X] = AddPixels(Dst[X], Dst[X - 1]);
			}

			const int32_t TileWidth = 1 << Transform.Bits;
			const int32_t Mask = TileWidth - 1;
			const int32_t TilesPerRow = SubSampleSize(Width, Transform.Bits);

			for (int32_t Y = 1; Y < Height; ++Y)
			{
				const int32_t Row = Y * Width;
				// First pixel of every row follows the top neighbour.
				Dst[Row] = AddPixels(Dst[Row], Dst[Row - Width]);

				const uint32_t* ModeRow = Transform.Data.data() + (Y >> Transform.Bits) * TilesPerRow;

				int32_t X = 1;
				while (X < Width)
				{
					const int32_t Mode = static_cast<int32_t>((ModeRow[X >> Transform.Bits] >> 8) & 0xf);
					int32_t XEnd = (X & ~Mask) + TileWidth;
					if (XEnd > Width)
					{
						XEnd = Width;
					}
					for (; X < XEnd; ++X)
					{
						const int32_t Index = Row + X;
						const uint32_t L = Dst[Index - 1];
						const uint32_t T = Dst[Index - Width];
						const uint32_t TL = Dst[Index - Width - 1];
						// For the last column this intentionally wraps onto the first
						// pixel of the current row, mirroring reference decoders.
						const uint32_t TR = Dst[Index - Width + 1];
						Dst[Index] = AddPixels(Dst[Index], Predict(Mode, L, T, TL, TR));
					}
				}
			}
		}

		inline int32_t ColorTransformDelta(int8_t Predicted, int32_t Color)
		{
			return (static_cast<int32_t>(Predicted) * Color) >> 5;
		}

		void InverseCrossColor(const FTransform& Transform, const uint32_t* Src, uint32_t* Dst, int32_t Width, int32_t Height)
		{
			const int32_t TileWidth = 1 << Transform.Bits;
			const int32_t TilesPerRow = SubSampleSize(Width, Transform.Bits);

			for (int32_t Y = 0; Y < Height; ++Y)
			{
				const uint32_t* Palette = Transform.Data.data() + (Y >> Transform.Bits) * TilesPerRow;
				const int32_t Row = Y * Width;

				for (int32_t Tile = 0; Tile * TileWidth < Width; ++Tile)
				{
					const uint32_t Multipliers = Palette[Tile];
					const int8_t GreenToRed = static_cast<int8_t>(Multipliers & 0xff);
					const int8_t GreenToBlue = static_cast<int8_t>((Multipliers >> 8) & 0xff);
					const int8_t RedToBlue = static_cast<int8_t>((Multipliers >> 16) & 0xff);

					const int32_t XEnd = (Tile + 1) * TileWidth > Width ? Width : (Tile + 1) * TileWidth;
					for (int32_t X = Tile * TileWidth; X < XEnd; ++X)
					{
						const uint32_t Pixel = Src[Row + X];
						// Green and the reconstructed red are interpreted as signed
						// bytes by the reference implementation; treating them as
						// unsigned changes the product by 8 * multiplier.
						const int32_t Green = static_cast<int8_t>((Pixel >> 8) & 0xff);
						const int32_t Red = static_cast<int32_t>((Pixel >> 16) & 0xff);
						const int32_t Blue = static_cast<int32_t>(Pixel & 0xff);

						const int32_t NewRed = (Red + ColorTransformDelta(GreenToRed, Green)) & 0xff;
						const int32_t NewBlue = (Blue + ColorTransformDelta(GreenToBlue, Green) +
							ColorTransformDelta(RedToBlue, static_cast<int8_t>(NewRed))) & 0xff;

						Dst[Row + X] = (Pixel & 0xff00ff00u) | (static_cast<uint32_t>(NewRed) << 16) | static_cast<uint32_t>(NewBlue);
					}
				}
			}
		}

		void InverseSubtractGreen(const uint32_t* Src, uint32_t* Dst, int32_t Width, int32_t Height)
		{
			for (int32_t Y = 0; Y < Height; ++Y)
			{
				const int32_t Row = Y * Width;
				for (int32_t X = 0; X < Width; ++X)
				{
					const uint32_t Pixel = Src[Row + X];
					const uint32_t Green = (Pixel >> 8) & 0xff;
					const uint32_t Red = (((Pixel >> 16) & 0xff) + Green) & 0xff;
					const uint32_t Blue = ((Pixel & 0xff) + Green) & 0xff;
					Dst[Row + X] = (Pixel & 0xff00ff00u) | (Red << 16) | Blue;
				}
			}
		}

		void InverseColorIndexing(const FTransform& Transform, const uint32_t* Src, uint32_t* Dst, int32_t Width, int32_t Height)
		{
			const int32_t BitsPerPixel = 8 >> Transform.Bits;
			const uint32_t* ColorMap = Transform.Data.data();

			if (BitsPerPixel == 8)
			{
				for (int32_t Y = 0; Y < Height; ++Y)
				{
					const int32_t Row = Y * Width;
					for (int32_t X = 0; X < Width; ++X)
					{
						// Palette indices live in the green byte of the decoded pixel.
						Dst[Row + X] = ColorMap[(Src[Row + X] >> 8) & 0xff];
					}
				}
				return;
			}

			const int32_t PixelsPerByte = 1 << Transform.Bits;
			const int32_t CountMask = PixelsPerByte - 1;
			const uint32_t BitMask = (1u << BitsPerPixel) - 1u;
			const int32_t SrcStride = SubSampleSize(Transform.XSize, Transform.Bits);

			for (int32_t Y = 0; Y < Height; ++Y)
			{
				const int32_t SrcRow = Y * SrcStride;
				const int32_t DstRow = Y * Width;
				uint32_t Packed = 0;
				for (int32_t X = 0; X < Width; ++X)
				{
					if ((X & CountMask) == 0)
					{
						Packed = (Src[SrcRow + (X >> Transform.Bits)] >> 8) & 0xff;
					}
					Dst[DstRow + X] = ColorMap[Packed & BitMask];
					Packed >>= BitsPerPixel;
				}
			}
		}

		/** Expands the delta coded palette into ARGB entries, padded to 2^bpp. */
		void ExpandPalette(FTransform& Transform, int32_t NumColors)
		{
			const int32_t BitsPerPixel = 8 >> Transform.Bits;
			const int32_t FinalNumColors = 1 << BitsPerPixel;

			std::vector<uint8_t> Bytes(static_cast<size_t>(FinalNumColors) * 4, 0);
			const uint8_t* Raw = reinterpret_cast<const uint8_t*>(Transform.Data.data());
			for (int32_t i = 0; i < 4 * NumColors; ++i)
			{
				Bytes[i] = static_cast<uint8_t>(Raw[i] + (i >= 4 ? Bytes[i - 4] : 0));
			}

			Transform.Data.assign(FinalNumColors, 0);
			for (int32_t i = 0; i < FinalNumColors; ++i)
			{
				// Palette entries are decoded as ordinary VP8L pixels, so the
				// reconstructed 32 bit word is already in our internal 0xAARRGGBB
				// layout. Rebuild it byte by byte from the prefix summed buffer
				// (little endian: B, G, R, A).
				const uint32_t B = Bytes[i * 4 + 0];
				const uint32_t G = Bytes[i * 4 + 1];
				const uint32_t R = Bytes[i * 4 + 2];
				const uint32_t A = Bytes[i * 4 + 3];
				Transform.Data[i] = (A << 24) | (R << 16) | (G << 8) | B;
			}
		}

		// ------------------------------------------------------------------
		// Huffman code reading
		// ------------------------------------------------------------------

		bool ReadHuffmanCodeLengths(FBitReader& Reader, const uint8_t* CodeLengthCodeLengths,
			int32_t NumSymbols, std::vector<uint8_t>& CodeLengths)
		{
			static const uint8_t kExtraBits[3] = { 2, 3, 7 };
			static const uint8_t kRepeatOffsets[3] = { 3, 3, 11 };

			FHuffman CodeLengthHuffman;
			if (!CodeLengthHuffman.Build(CodeLengthCodeLengths, 19))
			{
				return false;
			}

			int32_t MaxSymbol = NumSymbols;
			uint32_t UseLength = 0;
			if (!Reader.ReadBits(1, UseLength))
			{
				return false;
			}
			if (UseLength)
			{
				uint32_t LengthNBits = 0;
				if (!Reader.ReadBits(3, LengthNBits))
				{
					return false;
				}
				LengthNBits = 2 + 2 * LengthNBits;
				uint32_t Value = 0;
				if (!Reader.ReadBits(static_cast<int32_t>(LengthNBits), Value))
				{
					return false;
				}
				MaxSymbol = 2 + static_cast<int32_t>(Value);
				if (MaxSymbol > NumSymbols)
				{
					return false;
				}
			}

			int32_t Symbol = 0;
			int32_t PreviousCodeLength = 8;
			while (Symbol < NumSymbols && MaxSymbol-- > 0)
			{
				const int32_t CodeLength = CodeLengthHuffman.Read(Reader);
				if (CodeLength < 0)
				{
					return false;
				}

				if (CodeLength < 16)
				{
					CodeLengths[Symbol++] = static_cast<uint8_t>(CodeLength);
					if (CodeLength != 0)
					{
						PreviousCodeLength = CodeLength;
					}
				}
				else
				{
					const int32_t Slot = CodeLength - 16;
					if (Slot > 2)
					{
						return false;
					}
					uint32_t Extra = 0;
					if (!Reader.ReadBits(kExtraBits[Slot], Extra))
					{
						return false;
					}
					const int32_t Repeat = static_cast<int32_t>(Extra) + kRepeatOffsets[Slot];
					if (Symbol + Repeat > NumSymbols)
					{
						return false;
					}
					const uint8_t Value = Slot == 0 ? static_cast<uint8_t>(PreviousCodeLength) : 0;
					for (int32_t i = 0; i < Repeat; ++i)
					{
						CodeLengths[Symbol++] = Value;
					}
				}
			}

			// Remaining symbols are unused.
			while (Symbol < NumSymbols)
			{
				CodeLengths[Symbol++] = 0;
			}

			return true;
		}

		bool ReadHuffmanCode(FBitReader& Reader, int32_t AlphabetSize, FHuffman& OutHuffman)
		{
			uint32_t SimpleCode = 0;
			if (!Reader.ReadBits(1, SimpleCode))
			{
				return false;
			}

			std::vector<uint8_t> Lengths(static_cast<size_t>(AlphabetSize), 0);

			if (SimpleCode)
			{
				uint32_t NumSymbols = 0;
				if (!Reader.ReadBits(1, NumSymbols))
				{
					return false;
				}
				++NumSymbols;

				uint32_t FirstSymbolIs8Bit = 0;
				if (!Reader.ReadBits(1, FirstSymbolIs8Bit))
				{
					return false;
				}

				uint32_t Symbol0 = 0;
				if (!Reader.ReadBits(FirstSymbolIs8Bit ? 8 : 1, Symbol0))
				{
					return false;
				}
				if (static_cast<int32_t>(Symbol0) >= AlphabetSize)
				{
					return false;
				}

				if (NumSymbols == 1)
				{
					// A one symbol code is legal and consumes no bits.
					OutHuffman.BuildSingle(static_cast<int32_t>(Symbol0));
					return true;
				}

				Lengths[Symbol0] = 1;

				uint32_t Symbol1 = 0;
				if (!Reader.ReadBits(8, Symbol1))
				{
					return false;
				}
				if (static_cast<int32_t>(Symbol1) >= AlphabetSize || Symbol1 == Symbol0)
				{
					return false;
				}
				Lengths[Symbol1] = 1;

				return OutHuffman.Build(Lengths.data(), AlphabetSize);
			}

			uint32_t NumCodes = 0;
			if (!Reader.ReadBits(4, NumCodes))
			{
				return false;
			}
			NumCodes += 4;

			uint8_t CodeLengthCodeLengths[19] = { 0 };
			for (uint32_t i = 0; i < NumCodes; ++i)
			{
				uint32_t Value = 0;
				if (!Reader.ReadBits(3, Value))
				{
					return false;
				}
				CodeLengthCodeLengths[kCodeLengthCodeOrder[i]] = static_cast<uint8_t>(Value);
			}

			if (!ReadHuffmanCodeLengths(Reader, CodeLengthCodeLengths, AlphabetSize, Lengths))
			{
				return false;
			}

			return OutHuffman.Build(Lengths.data(), AlphabetSize);
		}

		// ------------------------------------------------------------------
		// Image stream (recursive: transform images and meta huffman images)
		// ------------------------------------------------------------------

		struct FHtreeGroup
		{
			FHuffman Green;
			FHuffman Red;
			FHuffman Blue;
			FHuffman Alpha;
			FHuffman Distance;
		};

		class FColorCache
		{
		public:
			explicit FColorCache(int32_t InBits)
				: Bits(InBits)
				, Shift(32 - InBits)
				, Table(static_cast<size_t>(1) << InBits, 0)
			{
			}

			void Insert(uint32_t Color)
			{
				const uint32_t Hash = (Color * 0x1e35a7bdu) >> Shift;
				Table[Hash] = Color;
			}

			uint32_t Lookup(uint32_t Key) const
			{
				return Table[Key];
			}

		private:
			int32_t Bits;
			int32_t Shift;
			std::vector<uint32_t> Table;
		};

		bool DecodeImageStream(FBitReader& Reader, int32_t XSize, int32_t YSize, bool bLevel0,
			std::vector<uint32_t>& OutPixels, int32_t& OutWidth, int32_t& OutHeight);

		bool ReadHuffmanCodes(FBitReader& Reader, int32_t Width, int32_t Height, bool bLevel0,
			int32_t ColorCacheBits, std::vector<FHtreeGroup>& OutGroups,
			std::vector<uint32_t>& OutMetaImage, int32_t& OutMetaBits, int32_t& OutMetaWidth)
		{
			OutMetaImage.clear();
			OutMetaBits = 0;
			OutMetaWidth = 0;

			int32_t NumGroups = 1;
			if (bLevel0)
			{
				uint32_t bUseMeta = 0;
				if (!Reader.ReadBits(1, bUseMeta))
				{
					return false;
				}
				if (bUseMeta)
				{
					uint32_t Precision = 0;
					if (!Reader.ReadBits(3, Precision))
					{
						return false;
					}
					OutMetaBits = static_cast<int32_t>(Precision) + 2;
					const int32_t MetaWidth = SubSampleSize(Width, OutMetaBits);
					const int32_t MetaHeight = SubSampleSize(Height, OutMetaBits);
					OutMetaWidth = MetaWidth;

					int32_t DecodedWidth = 0;
					int32_t DecodedHeight = 0;
					if (!DecodeImageStream(Reader, MetaWidth, MetaHeight, /*bLevel0=*/false, OutMetaImage,
						DecodedWidth, DecodedHeight))
					{
						return false;
					}
					if (DecodedWidth != MetaWidth || DecodedHeight != MetaHeight)
					{
						return false;
					}

					for (uint32_t& Pixel : OutMetaImage)
					{
						const uint32_t Group = (Pixel >> 8) & 0xffff;
						Pixel = Group;
						if (static_cast<int32_t>(Group) + 1 > NumGroups)
						{
							NumGroups = static_cast<int32_t>(Group) + 1;
						}
					}
				}
			}

			if (NumGroups <= 0 || NumGroups > (1 << 16))
			{
				return false;
			}

			OutGroups.assign(static_cast<size_t>(NumGroups), FHtreeGroup());

			const int32_t CacheSize = ColorCacheBits > 0 ? (1 << ColorCacheBits) : 0;
			const int32_t GreenAlphabet = 256 + 24 + CacheSize;

			for (int32_t i = 0; i < NumGroups; ++i)
			{
				FHtreeGroup& Group = OutGroups[static_cast<size_t>(i)];
				if (!ReadHuffmanCode(Reader, GreenAlphabet, Group.Green) ||
					!ReadHuffmanCode(Reader, 256, Group.Red) ||
					!ReadHuffmanCode(Reader, 256, Group.Blue) ||
					!ReadHuffmanCode(Reader, 256, Group.Alpha) ||
					!ReadHuffmanCode(Reader, 40, Group.Distance))
				{
					return false;
				}
			}

			return true;
		}

		bool DecodeImageData(FBitReader& Reader, int32_t Width, int32_t Height,
			const std::vector<FHtreeGroup>& Groups, const std::vector<uint32_t>& MetaImage,
			int32_t MetaBits, int32_t MetaWidth, int32_t ColorCacheBits, std::vector<uint32_t>& OutPixels)
		{
			const int64_t Total = static_cast<int64_t>(Width) * Height;
			OutPixels.assign(static_cast<size_t>(Total), 0u);

			FColorCache Cache(ColorCacheBits > 0 ? ColorCacheBits : 1);
			const bool bHasCache = ColorCacheBits > 0;

			int64_t Pos = 0;
			int64_t LastCached = 0;
			const FHtreeGroup* Group = nullptr;

			auto UpdateGroup = [&](int64_t Index)
			{
				if (MetaImage.empty())
				{
					Group = &Groups[0];
				}
				else
				{
					const int32_t X = static_cast<int32_t>(Index % Width);
					const int32_t Y = static_cast<int32_t>(Index / Width);
					const int32_t MetaIndex = (Y >> MetaBits) * MetaWidth + (X >> MetaBits);
					const uint32_t GroupIndex = MetaImage[static_cast<size_t>(MetaIndex)];
					Group = &Groups[GroupIndex < Groups.size() ? GroupIndex : 0];
				}
			};

			UpdateGroup(0);

			while (Pos < Total)
			{
				const int32_t Code = Group->Green.Read(Reader);
				if (Code < 0)
				{
					return false;
				}

				if (Code < 256)
				{
					const int32_t Red = Group->Red.Read(Reader);
					const int32_t Blue = Group->Blue.Read(Reader);
					const int32_t Alpha = Group->Alpha.Read(Reader);
					if (Red < 0 || Blue < 0 || Alpha < 0)
					{
						return false;
					}

					const uint32_t Pixel = (static_cast<uint32_t>(Alpha) << 24) |
						(static_cast<uint32_t>(Red) << 16) |
						(static_cast<uint32_t>(Code) << 8) |
						static_cast<uint32_t>(Blue);

					OutPixels[static_cast<size_t>(Pos++)] = Pixel;
					UpdateGroup(Pos);
				}
				else if (Code < 256 + 24)
				{
					const int32_t Length = GetCopyValue(Code - 256, Reader);
					const int32_t DistanceSymbol = Group->Distance.Read(Reader);
					if (DistanceSymbol < 0)
					{
						return false;
					}
					const int32_t DistanceCode = GetCopyValue(DistanceSymbol, Reader);

					const int32_t Distance = PlaneCodeToDistance(Width, DistanceCode);
					if (Distance > Pos || Length <= 0 || Pos + Length > Total)
					{
						return false;
					}

					for (int32_t i = 0; i < Length; ++i)
					{
						OutPixels[static_cast<size_t>(Pos)] = OutPixels[static_cast<size_t>(Pos - Distance)];
						++Pos;
					}
					UpdateGroup(Pos < Total ? Pos : Total - 1);
				}
				else
				{
					if (!bHasCache)
					{
						return false;
					}
					while (LastCached < Pos)
					{
						Cache.Insert(OutPixels[static_cast<size_t>(LastCached++)]);
					}
					const uint32_t Key = static_cast<uint32_t>(Code - (256 + 24));
					if (static_cast<int32_t>(Key) >= (1 << ColorCacheBits))
					{
						return false;
					}
					OutPixels[static_cast<size_t>(Pos++)] = Cache.Lookup(Key);
					UpdateGroup(Pos);
				}
			}

			return true;
		}

		bool DecodeImageStream(FBitReader& Reader, int32_t XSize, int32_t YSize, bool bLevel0,
			std::vector<uint32_t>& OutPixels, int32_t& OutWidth, int32_t& OutHeight)
		{
			if (XSize <= 0 || YSize <= 0 || static_cast<int64_t>(XSize) * YSize > (1ll << 26))
			{
				return false;
			}

			std::vector<FTransform> Transforms;
			int32_t CurrentWidth = XSize;
			int32_t CurrentHeight = YSize;

			if (bLevel0)
			{
				for (;;)
				{
					uint32_t bHasTransform = 0;
					if (!Reader.ReadBits(1, bHasTransform))
					{
						return false;
					}
					if (!bHasTransform)
					{
						break;
					}

					uint32_t TypeBits = 0;
					if (!Reader.ReadBits(2, TypeBits))
					{
						return false;
					}

					FTransform Transform;
					Transform.Type = static_cast<ETransformType>(TypeBits);
					Transform.XSize = CurrentWidth;
					Transform.YSize = CurrentHeight;

					if (Transform.Type == ETransformType::Predictor || Transform.Type == ETransformType::CrossColor)
					{
						uint32_t Bits = 0;
						if (!Reader.ReadBits(3, Bits))
						{
							return false;
						}
						Transform.Bits = static_cast<int32_t>(Bits) + 2;

						const int32_t SubWidth = SubSampleSize(CurrentWidth, Transform.Bits);
						const int32_t SubHeight = SubSampleSize(CurrentHeight, Transform.Bits);
						int32_t DecodedWidth = 0;
						int32_t DecodedHeight = 0;
						if (!DecodeImageStream(Reader, SubWidth, SubHeight, /*bLevel0=*/false, Transform.Data,
							DecodedWidth, DecodedHeight))
						{
							return false;
						}
						if (DecodedWidth != SubWidth || DecodedHeight != SubHeight)
						{
							return false;
						}
					}
					else if (Transform.Type == ETransformType::ColorIndexing)
					{
						uint32_t NumColorsMinusOne = 0;
						if (!Reader.ReadBits(8, NumColorsMinusOne))
						{
							return false;
						}
						const int32_t NumColors = static_cast<int32_t>(NumColorsMinusOne) + 1;

						const int32_t Bits = (NumColors > 16) ? 0 : (NumColors > 4) ? 1 : (NumColors > 2) ? 2 : 3;
						Transform.Bits = Bits;
						CurrentWidth = SubSampleSize(Transform.XSize, Bits);

						int32_t DecodedWidth = 0;
						int32_t DecodedHeight = 0;
						if (!DecodeImageStream(Reader, NumColors, 1, /*bLevel0=*/false, Transform.Data,
							DecodedWidth, DecodedHeight))
						{
							return false;
						}
						if (DecodedWidth != NumColors || DecodedHeight != 1)
						{
							return false;
						}
						ExpandPalette(Transform, NumColors);
					}

					Transforms.push_back(std::move(Transform));
				}
			}

			int32_t ColorCacheBits = 0;
			{
				uint32_t bHasCache = 0;
				if (!Reader.ReadBits(1, bHasCache))
				{
					return false;
				}
				if (bHasCache)
				{
					uint32_t Bits = 0;
					if (!Reader.ReadBits(4, Bits))
					{
						return false;
					}
					if (Bits < 1 || Bits > 11)
					{
						return false;
					}
					ColorCacheBits = static_cast<int32_t>(Bits);
				}
			}

			std::vector<FHtreeGroup> Groups;
			std::vector<uint32_t> MetaImage;
			int32_t MetaBits = 0;
			int32_t MetaWidth = 0;
			if (!ReadHuffmanCodes(Reader, CurrentWidth, CurrentHeight, bLevel0, ColorCacheBits,
				Groups, MetaImage, MetaBits, MetaWidth))
			{
				return false;
			}

			if (!DecodeImageData(Reader, CurrentWidth, CurrentHeight, Groups, MetaImage, MetaBits,
				MetaWidth, ColorCacheBits, OutPixels))
			{
				return false;
			}

			// Inverse transforms, last declared first.
			for (int32_t i = static_cast<int32_t>(Transforms.size()) - 1; i >= 0; --i)
			{
				const FTransform& Transform = Transforms[static_cast<size_t>(i)];
				std::vector<uint32_t> Out(static_cast<size_t>(Transform.XSize) * Transform.YSize);

				switch (Transform.Type)
				{
				case ETransformType::Predictor:
					InversePredictor(Transform, OutPixels.data(), Out.data(), Transform.XSize, Transform.YSize);
					break;
				case ETransformType::CrossColor:
					InverseCrossColor(Transform, OutPixels.data(), Out.data(), Transform.XSize, Transform.YSize);
					break;
				case ETransformType::SubtractGreen:
					InverseSubtractGreen(OutPixels.data(), Out.data(), Transform.XSize, Transform.YSize);
					break;
				case ETransformType::ColorIndexing:
					InverseColorIndexing(Transform, OutPixels.data(), Out.data(), Transform.XSize, Transform.YSize);
					break;
				}

				OutPixels.swap(Out);
				CurrentWidth = Transform.XSize;
				CurrentHeight = Transform.YSize;
			}

			OutWidth = CurrentWidth;
			OutHeight = CurrentHeight;
			return true;
		}

		// ------------------------------------------------------------------
		// Container
		// ------------------------------------------------------------------

		struct FChunkRef
		{
			const uint8_t* Payload = nullptr;
			size_t Size = 0;
		};

		bool FindVP8LChunk(const uint8_t* Data, size_t Size, FChunkRef& OutChunk, std::string* OutError)
		{
			if (Size < 20 || std::memcmp(Data, "RIFF", 4) != 0 || std::memcmp(Data + 8, "WEBP", 4) != 0)
			{
				if (OutError)
				{
					*OutError = "not a RIFF/WEBP file";
				}
				return false;
			}

			size_t Offset = 12;
			bool bSawLossy = false;
			while (Offset + 8 <= Size)
			{
				const uint8_t* Chunk = Data + Offset;
				const uint32_t ChunkSize = static_cast<uint32_t>(Chunk[4]) | (static_cast<uint32_t>(Chunk[5]) << 8) |
					(static_cast<uint32_t>(Chunk[6]) << 16) | (static_cast<uint32_t>(Chunk[7]) << 24);

				const size_t PayloadOffset = Offset + 8;
				if (PayloadOffset + ChunkSize > Size)
				{
					break;
				}

				if (std::memcmp(Chunk, "VP8L", 4) == 0)
				{
					OutChunk.Payload = Data + PayloadOffset;
					OutChunk.Size = ChunkSize;
					return true;
				}
				if (std::memcmp(Chunk, "VP8 ", 4) == 0)
				{
					bSawLossy = true;
				}

				Offset = PayloadOffset + ChunkSize + (ChunkSize & 1);
			}

			if (OutError)
			{
				*OutError = bSawLossy
					? "lossy VP8 payloads are not supported (SOG requires lossless WebP)"
					: "no VP8L chunk found";
			}
			return false;
		}

		bool ParseHeader(FBitReader& Reader, int32_t& OutWidth, int32_t& OutHeight)
		{
			uint32_t Signature = 0;
			if (!Reader.ReadBits(8, Signature) || Signature != 0x2f)
			{
				return false;
			}

			uint32_t Width = 0;
			uint32_t Height = 0;
			if (!Reader.ReadBits(14, Width) || !Reader.ReadBits(14, Height))
			{
				return false;
			}

			uint32_t AlphaUsed = 0;
			uint32_t Version = 0;
			if (!Reader.ReadBits(1, AlphaUsed) || !Reader.ReadBits(3, Version))
			{
				return false;
			}

			OutWidth = static_cast<int32_t>(Width) + 1;
			OutHeight = static_cast<int32_t>(Height) + 1;
			return Version == 0;
		}
	}

	bool ReadSize(const uint8_t* Data, size_t Size, int32_t& OutWidth, int32_t& OutHeight, std::string* OutError)
	{
		FChunkRef Chunk;
		if (!FindVP8LChunk(Data, Size, Chunk, OutError))
		{
			return false;
		}
		FBitReader Reader(Chunk.Payload, Chunk.Size);
		if (!ParseHeader(Reader, OutWidth, OutHeight))
		{
			if (OutError)
			{
				*OutError = "invalid VP8L header";
			}
			return false;
		}
		return true;
	}

	bool Decode(const uint8_t* Data, size_t Size, FImage& OutImage, std::string* OutError)
	{
		FChunkRef Chunk;
		if (!FindVP8LChunk(Data, Size, Chunk, OutError))
		{
			return false;
		}

		FBitReader Reader(Chunk.Payload, Chunk.Size);

		int32_t Width = 0;
		int32_t Height = 0;
		if (!ParseHeader(Reader, Width, Height))
		{
			if (OutError)
			{
				*OutError = "invalid VP8L header";
			}
			return false;
		}

		std::vector<uint32_t> Pixels;
		int32_t DecodedWidth = 0;
		int32_t DecodedHeight = 0;
		if (!DecodeImageStream(Reader, Width, Height, /*bLevel0=*/true, Pixels, DecodedWidth, DecodedHeight))
		{
			if (OutError)
			{
				*OutError = "corrupt VP8L bitstream";
			}
			return false;
		}

		if (DecodedWidth != Width || DecodedHeight != Height)
		{
			if (OutError)
			{
				*OutError = "decoded dimensions do not match header";
			}
			return false;
		}

		OutImage.Width = Width;
		OutImage.Height = Height;
		OutImage.Pixels = std::move(Pixels);
		return true;
	}
}
