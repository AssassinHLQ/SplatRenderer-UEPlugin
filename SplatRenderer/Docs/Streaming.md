# Streaming and LOD

The importer loads a scene into one asset, which means the whole thing has to fit
in memory and in VRAM. That works up to a few million splats. Above that - and
"above that" includes the 100M+ captures people are producing now - the only way
to render it is to keep a bounded working set and swap chunks in and out.

That is what a **GSP stream pack** is for.

## 1. What a pack contains

A pack is one file holding an octree of chunks, where every chunk carries a chain
of decimated copies:

```
[header 128 B] [node table: 192 B per node] [payloads: raw splat records]
```

Header fields: magic (`GSPK`), version, node count, max level, node table
offset, total splat count, record flags, record stride, scene bounds.

Per node: centre, radius, bounds, parent/child links, octree level, and up to 8
LOD entries of `{offset, count}`. Each LOD is a strided subsample of the chunk,
ordered along a Morton curve so a stride keeps spatial coverage instead of
clumping:

| LOD | splat count |
| --- | --- |
| 0 | every splat in the chunk |
| 1 | 1/2 |
| 2 | 1/4 |
| 3 | 1/8 |
| ... | ... |

A payload record is 14 floats (56 bytes):

| offset | contents |
| --- | --- |
| 0 | position x, y, z |
| 12 | scale x, y, z (linear) |
| 24 | rotation x, y, z, w |
| 40 | colour r, g, b, opacity |
| 56 | normal x, y, z (only when the normals flag is set) |
| 68 | metallic, roughness (only when the MR flag is set) |

Stride is 56, 68 or 76 bytes depending on which optional channels are present,
so a pack can feed the relighting path too.

## 2. Building a pack

```
Splat.BuildStreamPack <input> <output.gsp> [TargetNodeSplats] [MaxLods] [LccLod]
```

Any importable source works: `.ply`, `.sog`, `.spz`, `.ksplat`, `.lcc`,
`.lcc2`, `.ssproj`. Defaults: 65536 splats per chunk, 5 LOD steps, LCC LOD 0
(finest).

How it builds:

1. Quantise every position to a 21 bit Morton code (63 bits total).
2. Counting-sort all splats into a root grid sized so a cell averages
   `TargetNodeSplats`.
3. Sort each cell by Morton code, then recurse: split by the next three Morton
   bits until a chunk fits the target size. A cell that cannot be split by
   Morton (duplicate points) falls back to a median split, so recursion always
   terminates.
4. Emit each chunk's LOD chain by striding the Morton-ordered range.
5. Write payloads, then patch the header and node table with the real offsets.

### Two builders

`Splat.BuildStreamPack` picks the builder from the input extension:

- **`.ply` → streaming builder.** The file is never loaded. One pass computes
  bounds, one pass decodes records and spills them into per-cell files, then one
  pass per cell sorts, splits and emits LODs. Peak memory is bounded by the cell
  size (a few hundred MB), not by the scene.
- **anything else → in-memory builder.** The file is imported as usual (56 B per
  splat plus ~12 B for the index) and packed from that. Fine up to tens of
  millions; a billion would need ~70 GB of RAM.

The streaming path only accepts `binary_little_endian` PLY. Anything else falls
back to the in-memory path with a warning, so the command never silently does
the wrong thing.

A pack is roughly 1.8x the source size because of the LOD chains.

The same file can be read back by `Splat.TestStream` to confirm the result.

## 3. Rendering a pack

Add a **Gaussian Stream Component** to an actor and point `PackPath` at the
`.gsp` (absolute, or relative to the project directory). The component:

- selects chunks from each rendered view's position,
- picks a LOD per chunk,
- loads the chosen payloads on worker threads,
- creates one transient splat asset + child splat component per resident chunk,
- drops chunks that fall outside the budget or the view.

Because each chunk is its own primitive, loading a chunk only uploads that
chunk. No full-scene re-upload ever happens.

### LOD policy

A chunk's on-screen radius in pixels is

```
screenRadius = radius * (viewportHeight / 2 / tan(fov/2)) / distance
```

and the LOD is `floor(log2(FullDetailRadiusPx / screenRadius))`, clamped to the
chunk's chain. Halving the on-screen size costs one LOD step, which keeps splat
density roughly constant as the camera moves away.

### Budget

`SplatBudget` caps resident splats (default 6M). Chunks are taken in descending
on-screen size; a chunk that does not fit is retried at a coarser LOD before
being skipped. `r.Gaussians.MaxSplats` must be at least as large as the budget:
it is the hard ceiling on what one view may submit. Since the render pass sizes
its transient buffers to the splats actually submitted, a high ceiling costs
nothing until it is used.

For 100M splat scenes a budget of 2-4M is a sensible starting point: that is
~2-4% of the scene resident at any moment.

### Properties

| property | meaning |
| --- | --- |
| `PackPath` | `.gsp` file |
| `SplatBudget` | resident splat cap |
| `MaxDrawDistance` | chunks beyond this are not loaded (0 = unlimited) |
| `FullDetailRadiusPx` | screen radius that gets LOD 0 |
| `MinRadiusPx` | chunks smaller than this are not drawn |
| `AssumedViewportHeight` | pixels used by the LOD maths |
| `UpdateInterval` | seconds between selection passes |
| `MaxLoadsPerUpdate` | chunks loaded per pass |
| `EvictionDelay` | passes a chunk must be unwanted before it is dropped |
| `bLoadSynchronously` | blocking loads, for automated tests |

## 4. Verifying

```
Splat.TestStream <pack.gsp> [Budget]
Splat.TestStreamComponent <pack.gsp> [Budget]
```

`Splat.TestStream` prints the node count, LOD chain distribution, selection
results for a camera walking from outside the scene to its centre, and reads the
largest chunk end to end.

`Splat.TestStreamComponent` spawns a real component with synchronous loads,
reports what became resident, then moves the "camera" a million centimetres away
to confirm the resident set collapses.

## 5. Measured

UE 5.9, Windows, `-nullrhi`, single machine (no GPU timing):

| scene | build | pack | nodes | resident at 3M budget |
| --- | --- | --- | --- | --- |
| 6,155,054 splats (real SOG capture) | 1.77 s import + 2.09 s build | 605 MB | 417 | 144 nodes / 2,999,999 splats |
| 20,000,000 splats (synthetic PLY) | 2.58 s import + 9.23 s build | 1,923 MB | 1,392 | 182 nodes / 2,999,860 splats |
| 100,000,000 splats (synthetic PLY, streaming builder) | **72 s, no import** | 9,830 MB | 5,400 | 360 nodes / 5,999,941 splats |

The 100M build sampled 3.18 GB of process memory at its peak - including the
editor itself - which is the point of the streaming builder: the 5.3 GB source
file is read in 4 MB batches and never materialises as splat structs.

Selection cost is 0.03-0.14 ms for 400-1400 nodes. Reading one 65k splat chunk
takes 3.0 ms (SSD, 3.6 MB) to 6.7 ms. Filling the budget from scratch takes
0.36-0.40 s because the test loads synchronously; the async path spreads the same
work over frames (`MaxLoadsPerUpdate`).

With the default 6M budget the 6.15M capture converges to 375 nodes /
5,999,999 splats in 6 passes (852 ms with synchronous loads), i.e. 97.7% of the
scene resident. Moving the camera far enough that the scene is sub-pixel drops
the resident set to 0 nodes / 0 splats in one pass, which is the eviction path
working.

The 20M case keeps 15% of the scene resident; a 100M scene at the same budget
keeps 3%. That is the whole point of the format - the pack scales, the working
set does not.

## 6. Known limits

- **Selection is distance based, not frustum based.** Chunks behind the camera
  stay resident until they fall outside `MaxDrawDistance`. Adding a conservative
  behind-camera test is straightforward; a full frustum test needs the view
  rotation, which the component does not currently read.
- **Every resident chunk is a primitive.** A few hundred is fine, a few thousand
  is not. Keep chunks large (64k splats) when budgeting.
- **No virtual texturing / GPU-driven cluster selection.** This is a CPU policy
  over a flat node table, not a GPU-side LOD system.
- **The streaming builder only reads PLY.** SOG / SPZ / KSPLAT / LCC inputs still
  go through the in-memory path, so their peak is bounded by the imported scene.
- **One cell must fit in memory.** If a scene is so clustered that a single
  spatial cell exceeds 1 GB after bucketing, the build stops with an actionable
  message instead of thrashing; rebuild with a smaller `TargetNodeSplats`.
