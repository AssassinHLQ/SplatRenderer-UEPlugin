# Collision

Splats are pixels, not geometry: without a collision body the player walks
straight through the scene. This builds one out of the splats themselves.

The pipeline is the same one `splat-transform` exposes on its command line -
occupancy voxelisation, optional sealing, optional ground fill, optional capsule
carve, then a surface mesh - so the knobs mean the same thing.

## Using it

**In the editor:** select a `CSGaussianComponent`, open *Gaussian Splats →
Collision*, set the values and press **Generate Collision**. An invisible
procedural mesh is attached with *complex as simple* collision and the `BlockAll`
profile. **Clear Collision** removes it.

**From the console:**

```
Splat.GenerateCollision <file> [Voxel=5] [Opacity=0.1] [Fill=none|external|floor]
                              [FillSize=160] [Carve=h,r] [Seed=x,y,z] [Smooth=2]
```

The command imports the file, builds the mesh, attaches it to a real component
and then casts a ray straight down through the middle of the scene, printing
`hit at ...` or `MISS`. That last step is the point: it proves the body is
queryable, not just that some triangles exist.

## Parameters

| this plugin | splat-transform | meaning |
| --- | --- | --- |
| `Voxel=5` (cm) | `--voxel-size 0.05` (m) | voxel edge; same physical size |
| `Opacity=0.1` | `--voxel-opacity 0.1` | splats below this opacity do not fill voxels |
| `Fill=external` | `--voxel-external-fill [1.6]` | seal the volume from outside (rooms, interiors) |
| `Fill=floor` | `--voxel-floor-fill [1.6]` | fill each column up to its lowest surface (terrain) |
| `FillSize=160` (cm) | the optional `[size]` above | dilation applied before filling, to bridge gaps |
| `Carve=h,r` | `--voxel-carve [h,r]` | clear capsule-shaped navigable space from the seed |
| `Seed=x,y,z` (cm) | `--seed-pos` | where the carve flood fill starts |
| `Smooth=2` | `--collision-mesh smooth` | Laplacian passes on the extracted surface |

Defaults match splat-transform's: 5 cm voxels, 0.1 opacity, 1.6 m fill distance,
1.6 m by 0.2 m capsule.

## What each step does

1. **Occupancy.** Every splat above the opacity threshold marks the voxels its
   2-sigma ellipsoid touches, tested in the splat's local frame so the shape
   follows the splat's rotation instead of its bounding box. Splats much larger
   than a voxel only mark their centre cell, so a stray huge splat cannot flood
   the grid.
2. **External fill.** Dilate by `FillSize`, flood fill the empty space reachable
   from the grid boundary, then mark every unreached empty voxel solid. This
   seals a room from the outside; it is skipped when the outside is reachable
   from the seed.
3. **Floor fill.** For every `(x, y)` column, everything below the first solid
   voxel becomes solid. That turns an open scan into a walkable volume without
   needing a closed shell.
4. **Carve.** Flood fill from the seed over cells that have `CarveHeight` of
   clearance, then clear solid voxels within `CarveRadius` of the reached cells.
   Interior scans become navigable instead of fully solid.
5. **Surface extraction.** One quad per solid/empty voxel boundary, vertices
   welded on a shared corner grid, then optional Laplacian smoothing. Winding is
   not important: the mesh is hidden and only used for collision.

## Limits

- **Static assets only.** A streamed `.gsp` scene would need per-chunk bodies and
  a streaming-aware rebuild; the component button works on `UCSGaussianSplatAsset`.
- **Grid budget.** The voxel grid is capped at 256M cells (256 MB). Bigger scenes
  need a bigger `VoxelSize`; the error message says what to use.
- **Smoothing shrinks.** Laplacian passes pull the surface inwards by roughly a
  voxel. Keep `Smooth` at 0-2 for collision you intend to walk on.
- **One body per component.** The collision mesh is rebuilt from scratch each
  time; there is no incremental update.
