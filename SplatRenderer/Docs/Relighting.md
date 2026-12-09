# 重打光与阴影实现说明

本插件把 StarLightGS 的重打光与原生阴影一并继承了过来。本文说明它为什么能做到
「泼溅像普通几何一样被照亮」，以及代价是什么。

---

## 1. 两条渲染路径

`FGSViewExtension` 每帧按泼溅是否可重打光分成两队：

```
IGaussianSplatInterface
├── Relightable    → PostRenderBasePassDeferred_RenderThread
│                     ├─ GSplatGBuffer（BaseColor / Normal / Depth+MR / Velocity）
│                     ├─ GaussianSplattingPass（视锥剔除 → HZB 遮挡剔除 → GPU Radix 排序 → 光栅化）
│                     └─ GSCompositionPass（把中间结果写进场景 GBuffer 的 MRT）
└── NonRelightable → PrePostProcessPass_RenderThread
                      └─ 直接混合到 SceneColor（alpha blending，按深度排序，后到前）
```

关键点：重打光泼溅**不自己算光照**，它只把几何属性填进 GBuffer，然后完全交给引擎的
延迟光照、Lumen、屏幕空间反射与后处理。这就是为什么它和网格的观感一致，也为什么它
自动支持所有内置灯光类型。

代价：

- GBuffer 只能放**不透明**数据，所以重打光的泼溅被当作不透明几何；
  边缘 alpha 用 `r.Gaussians.AlphaCutoff` 丢弃，半透明过渡会变硬；
- 多个重叠泼溅在 GBuffer 里是「按深度最前面的那个」加上 alpha 加权混合，
  因此极透明区域可能出现边缘瑕疵。

## 2. 前置条件

泼溅要能重打光，资产必须同时具备：

1. **法线**（`bHasNormals` 且 `bUseNormals`）；
2. **metallic / roughness**（`bHasMetallicRoughness` 且 `bUseMetallicRoughness`）。

代码里的判定是 `FGaussianSplatData::SupportsRelighting()`。缺任意一项，泼溅会走
unlit 路径：正常显示、参与深度与速度，但不受光照影响。

| 来源 | 法线 | MR | 可重打光 |
| --- | --- | --- | --- |
| GS-IR 等可重打光管线导出的 PLY | ✅ | ✅ | ✅ |
| 普通 3DGS 训练的 PLY | ❌ | ❌ | ❌（可勾选「用默认值填充 MR」，但仍缺法线） |
| SOG（任意版本） | ❌ | ❌ | ❌，除非导入时勾选 **Estimate Normals** |
| 用 Estimate Normals 导入的 SOG | 估算 | 默认值 | ✅（近似） |

`r.Gaussians.Relighting 0` 可以全局关掉重打光，此时所有泼溅按 unlit 渲染。

## 3. 阴影投射

阴影不是「再画一遍泼溅」，而是把泼溅几何作为 **mesh batch** 送进引擎的阴影渲染管线：

- 顶点工厂在阴影 pass 里把每个泼溅重建成一个面向光源的四边形；
- 因此阴影会自动跟随所有内置灯光，并且**泼溅之间可以互相投影**（含自阴影）；
- 需要 **Virtual Shadow Maps**（Project Settings → Rendering → Shadow Map Method），
  且灯光与组件的 `Cast Shadows` / `Cast Dynamic Shadows` 都要打开。

性能与投影灯光数量线性相关，注意控制光源衰减半径。

## 4. 常用参数

| 参数 | 作用 |
| --- | --- |
| `r.Gaussians.AlphaCutoff` (0.3) | 合成到 GBuffer 时的 alpha 阈值；边缘有锯齿/灰边时调高 |
| `r.Gaussians.OpacityThreshold` (0) | 直接丢弃低不透明度泼溅，既提速也去「雾状浮点」 |
| `r.Gaussians.MaxSplats` (5e6) | 单帧上限；显存足够就调大 |
| `Splat Scale Multiplier`（组件） | 只改单个泼溅大小，不改模型尺度，用于填补空洞 |

## 5. 限制

- **不写 Lumen 场景**：泼溅不会把间接光/反射投到别的物体上（屏幕空间反射可以看到它）；
- **不支持光追**：包括光追阴影、MegaLights、硬件光追 Lumen；
- 阴影在 VSM 下不支持半透明，因此阴影体是硬边椭球；
- 裁剪体积在与非均匀缩放的父 Actor 组合时结果不正确（上游已知问题）。

## 6. 与 SOG 配合的实践建议

1. 优先用可重打光管线产出 PLY，只有在**分发体积**敏感时才用 SOG；
2. SOG + Estimate Normals 适合「大场景背景、远景、非特写」的泼溅，
   近景特写容易出现法线方向不自然的高光；
3. 如果场景里同时有 PLY 与 SOG 泼溅，注意两者的 base color 是否都做了 gamma 处理
   （PLY 默认不带 gamma 校正，SOG 默认带），否则会出现亮度不一致。
