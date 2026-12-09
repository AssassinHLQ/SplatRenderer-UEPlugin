# Supported file formats

The content browser importer accepts these extensions:

| extension | container | status |
| --- | --- | --- |
| `.ply` | 3DGS PLY (binary/ascii, float or quantised attributes) | full |
| `.sog` | PlayCanvas SOG bundle, v2 and v3 (meta.json + lossless WebP) | full |
| `.spz` | Niantic Spatial SPZ, v2 and v3 (gzip) | full |
| `.ksplat` | GaussianSplats3D KSPLAT, compression modes 0/1/2 | full |
| `.lcc` | Lixel CyberColor v1 bundle (meta.lcc + index/data/shcoef) | full |
| `.lcc2` | Lixel CyberColor v2 quadtree (meta.lcc2 + .sog/.spz chunks) | full |
| `.ssproj` | SuperSplat project archive (zip with document.json + PLY) | full |

Every reader is implemented in-tree; there is no third party splat SDK. The
only external dependencies are zlib (bundled with the engine) for gzip/deflate
and the existing in-tree WebP decoder for SOG.

## What each reader handles

**SPZ v2/v3.** The file is a single gzip stream holding a 16 byte header
(`NGSP`, version, splat count, SH degree, fractional bits, flags) followed by
position, alpha, colour, scale, rotation and SH blocks. Positions are signed
24 bit fixed point scaled by `1/2^fractionalBits`, scales are `exp(v/16 - 10)`,
colours are the DC harmonic quantised with the SPZ-specific 0.15 scale, and
rotations are either three int8 components with a derived `w` (v2) or the
smallest-three encoding (v3).

**KSPLAT.** A 4096 byte main header plus 1024 byte per-section headers, then
per-section bucket metadata and records. Mode 0 stores float attributes; modes 1
and 2 store 16 bit quantised positions relative to per-bucket centres, half
float scales/rotations, 8 bit colours and 8/16 bit harmonics. Only the position,
scale, rotation, colour and opacity channels are imported.

**LCC.** `meta.lcc` holds the attribute ranges and LOD count, `index.bin` holds
per-unit LOD tables, `data.bin` holds 32 byte records (float position, 8 bit
colour+opacity, 16 bit scales and rotation). Exactly one LOD is decoded -
that is the point of the format. `lcc_lod` selects it (-1 picks the most detailed
level that fits `LccMaxSplats`, 0 is the coarsest).

**LCC2.** `meta.lcc2` describes a quadtree whose leaves reference `[start, count)`
ranges inside separate `.sog` or `.spz` chunk files. The reader walks to the
depth matching the requested LOD, decodes each referenced chunk and concatenates
the requested rows.

**SSPROJ.** A zip archive containing `document.json` and one or more resource
PLYs. The reader parses the central directory itself (the engine's zip reader is
store-only, and projects are usually deflated), extracts the selected resource to
a temporary file, and hands it to the normal PLY importer. `SsprojIndex` picks
which resource/layer to import.

## Attribute conventions

All compressed formats go through one conversion path, unlike PLY which keeps
its own (it also handles SH coefficients and octahedral normals):

- **Colour:** SPZ/KSPLAT/LCC store the DC harmonic. It is converted to RGB with
  `dc * 0.28209 + 0.5` and clamped. SOG stores gamma space RGB and is linearised
  with a 2.2 power.
- **Scale:** stored linear (already exponentiated by the reader).
- **Rotation:** normalised and reordered to `(x, y, z, w)`.
- **Opacity:** clamped to `[0, 1]`. SOG v3 can exceed 1 for saturated splats.
- **Swizzle / unit scale:** applied afterwards from the import dialog, so a
  Z-up source behaves the same regardless of format.

## Not supported

| format | why |
| --- | --- |
| `.spz` v4 | The payload is split into ZSTD streams. zlib cannot decode ZSTD, and the engine does not ship a ZSTD decoder. Re-export as v3, PLY or SOG. |
| `.gsaf` (animated) | No public bitstream specification; the reference implementation ships as an Emscripten WASM module only. |
| `.splat` (antimatter15) | Trivial 32 byte records; not wired up because the 3DGS ecosystem has moved to SPZ/SOG. Adding it is ~40 lines if needed. |

## Verifying a file

```
Splat.ImportSplat <file> [estimate-normals]
```

Runs the same parse and import path the content browser uses, then prints splat
count, bounds, opacity range, whether normals/metallic-roughness are present,
whether relighting is possible, and the parse/import timings.
