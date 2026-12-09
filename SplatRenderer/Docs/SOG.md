# SOG 导入实现说明

本文说明插件如何读取 SOG 格式，以及为什么这样实现。

---

## 1. SOG 是什么

SOG（Spatially Ordered Gaussians）把高斯泼溅的全部属性**量化后写进一组无损 WebP 图片**，
再用 `meta.json` 描述量化参数。典型压缩率是同场景 PLY 的 15~20 倍。

一个 SOG 数据集 = 若干张属性图 + `meta.json`：

| 文件 | 作用 | 用到的通道 |
| --- | --- | --- |
| `meta.json` | 量化参数、文件名、泼溅数量 | — |
| `means_l.webp` / `means_u.webp` | 位置低 8 位 / 高 8 位 | RGB |
| `scales.webp` | 每轴尺寸，RGB 为 256 项码本索引 | RGB |
| `quats.webp` | 朝向（v2：26 bit smallest-three；v3：24 bit 指数映射） | RGB(A) |
| `sh0.webp` | DC 颜色码本索引 + 不透明度 | RGB / A |
| `shN_centroids.webp` / `shN_labels.webp` | 高阶 SH 调色板（可选） | RGB / RG(B) |

所有属性图**同一像素对应同一泼溅**，行优先、左上原点，索引 `i = x + y * W`。

单文件形态（`.sog`）就是把上述文件打成一个 zip。

### v2 与 v3 的差异

| 项 | v2 | v3 |
| --- | --- | --- |
| 四元数 | 26 bit smallest-three，A 存 mode(252..255) | 24 bit 指数映射，`p=(b-128)/127`，`w=cos(π/2·|p|)` |
| 不透明度 | `a / 255`（≤1） | `(a / 204)²`（可达 1.5625） |
| SH 阶数 | 1..3 | 1..4 |
| SH 调色板 | 最多 65536 项（16 bit 标签） | 最多 2^24 项（24 bit 标签） |
| blind data / extras | 无 | 可选 |

插件两种都实现了。

---

## 2. 代码结构

```
SplatRendererEditor/Private/Sog/
├── WebPLite.h / WebPLite.cpp     # 自研 VP8L（无损 WebP）解码器，零第三方依赖
├── SogReader.h / SogReader.cpp   # meta.json 解析 + 属性图解码 → FSogSplatArrays
└── SogTestCommand.cpp            # Splat.TestSog 控制台命令（引擎内自检）
```

导入链路：

```
UCSGaussianSplatFactory  (扩展名 .sog)
   └─ GSplatImporter::ParseSog   只读 meta.json，填导入选项
   └─ 导入对话框（含 Estimate Normals）
   └─ GSplatImporter::ImportSog  SogReader 解码 → 应用 swizzle/缩放/gamma → FGaussianSplatData
```

`SogReader` 通过 `FZipArchiveReader`（目录形态则直接读文件）拿到各个条目，再把字节交给
`WebPLite::Decode` 解码成 `0xAARRGGBB` 像素。解码在线程池上并行（`ParallelFor`）。

### 为什么自己写 WebP 解码器

- SOG 规范强制属性图使用**无损** WebP，因此只需要 VP8L 比特流，不需要有损 VP8；
- UE 的 `ImageWrapper` 模块不提供 WebP 解码，引入 libwebp 又要维护 ~90 个第三方 C 文件；
- 自研实现约 900 行，可编译进任何模块，也能脱离 UE 单独测试。

`WebPLite` 覆盖的 VP8L 特性：Huffman（含 meta Huffman 与单符号码）、颜色缓存、LZ77 反向引用、
四种变换（predictor 14 种模式、cross-color、subtract-green、color-indexing 调色板打包）。

---

## 3. 解码公式（与规范一致）

```
位置：qx = (means_u.r << 8) | means_l.r
      nx = lerp(mins[0], maxs[0], qx / 65535)
      x  = sign(nx) * (exp(|nx|) - 1)
尺寸：sx = exp(scales.codebook[scales.r])
颜色：r  = 0.5 + sh0.codebook[sh0.r] * SH_C0      (SH_C0 = 0.28209479)
不透明度：v2: a/255    v3: (a/204)^2
```

导入时按下列方式落到 UE 侧：

| 项目 | 处理 |
| --- | --- |
| 位置 | 应用导入 swizzle（默认 `+Z,+X,-Y`，与 PLY 一致）× ScaleFactor（默认 100，米→厘米） |
| 尺寸 | 取绝对值后同样 swizzle × ScaleFactor（SOG 已解码为线性，不再取 exp） |
| 朝向 | `SwizzleQuaternion` 保持手性，然后归一化 |
| 颜色 | 规范给出的是 **gamma 空间** RGB，导入时 `pow(2.2)` 转到线性（对应选项 *Apply Gamma Correction*） |
| 不透明度 | 直接取用并截断到 [0,1]（v3 可能 >1） |

---

## 4. 导入选项

`.sog` 导入对话框会把 PLY 的选项替换成适合 SOG 的默认值：

| 选项 | SOG 默认 | 说明 |
| --- | --- | --- |
| Import Normals | 关闭且禁用 | SOG 不存法线 |
| Import High-Order SH | 关闭且禁用 | 渲染器只用 DC |
| Import Metallic/Roughness | 关闭且禁用 | SOG 不含材质 |
| **Estimate Normals (SOG)** | 关闭 | 用泼溅椭球最薄轴估算法线，从而启用重打光 |
| Populate Metallic/Roughness With Default | 随法线估算自动置位 | 重打光要求 MR 存在 |
| Base Colour is RGB / Apply Gamma Correction / Import Opacity as Alpha | 开 | 与 SOG 编码一致 |
| Scale Factor | 100 | 米→厘米 |
| Swizzle | `+Z,+X,-Y` | 与 PLY 默认一致 |

### 法线估算的做法与局限

SOG 丢了法线，而重打光必须有法线。插件的兜底方案是：

1. 取每个泼溅椭球**最短的那根轴**作为局部法线（平面上训练的泼溅通常被压扁在切平面内）；
2. 用该泼溅的四元数旋转到世界空间；
3. 与「从模型质心指向该点」的方向点乘为负时翻转，保证朝外。

优点：O(N)、无邻域搜索、结果稳定。
缺点：**这是近似**。它无法恢复 GS-IR 训练出的真实材质法线，平面/薄壳场景尚可，
高频细节与凹面会偏。要做到物理正确的重打光，应使用带法线的训练管线产出 PLY。

---

## 5. 验证

### 5.1 解码器对拍（离线）

把 `WebPLite` 与 `libwebp 1.4.0` 的 `WebPDecodeRGBA` 输出逐字节比较：

- 合成用例 10 张：随机噪声、渐变、色块（触发调色板）、随机游走、带 alpha、1×1 / 2×2 / 3×5 / 17×1 / 1×17；
- 真实用例 2 个 `.sog` 的全部 7 张属性图（1680×1676，280 万泼溅 / 330 万泼溅）。

结果：**17/17 张图逐字节一致**，覆盖了 predictor / cross-color / subtract-green / color-indexing
四种变换、颜色缓存与 meta Huffman。

### 5.2 引擎内自检

编辑器控制台（或以 `-ExecCmds` 无人值守执行，注意 UE 用**逗号**分隔多条命令）：

```
Splat.TestSog D:/path/scene.sog          # 只解码，打印统计
Splat.ImportSog D:/path/scene.sog MyName # 走完整导入管线，再带法线估算重导入
```

`Splat.TestSog` 输出示例（真实文件，2,809,101 泼溅）：

```
--- SOG decode report ---
version         : 2 (generator 'splat-transform v1.10.2')
splats          : 2809101 (decoded 2809101)
bounds min      : X=-5.457 Y=-1.943 Z=-5.816
bounds max      : X=4.433 Y=1.107 Z=3.116
mean scale      : X=0.003 Y=0.004 Z=0.004
opacity range   : 0.0000 .. 0.9961
non finite      : 0
time            : meta 3.6 ms, splats 739.1 ms
```

`Splat.ImportSog` 会建资产到 `/Game/Splats`，随后把 `bEstimateNormals` 置位再重导入，
并断言最终 `SupportsRelighting() == true`：

```
imported in 6.61 s
[import]   splats=2809101 normals=0 mr=0 relight=0
reimport (estimate normals) succeeded in 1.39 s
[reimport] splats=2809101 normals=1 mr=1 relight=1
[reimport] normal[0]=X=0.504 Y=-0.849 Z=0.159 length=1.0000
```

### 5.3 实测数据

| 文件 | 泼溅数 | 解码耗时 |
| --- | --- | --- |
| 43 MB `.sog` | 2,809,101 | 739 ms |
| 92 MB `.sog` | 6,155,054 | 1,263 ms |

> 615 万泼溅的样例超过渲染器默认上限 `r.Gaussians.MaxSplats = 5000000`，
> 使用前请把该 CVar 调大（例如 `r.Gaussians.MaxSplats=7000000`）。

## 6. 限制

- `.sog` 若用 **deflate 压缩**条目（非 stored），当前会直接报错。SOG 规范推荐的产物
  （splat-transform / SuperSplat）都是 stored，实际不受影响。
- `shN` 与 blind data 解析但不导入，因此 SOG 资产缺少视角相关高光。
- SOG 是**有损**量化：位置 16 bit、尺寸/颜色码本 256 级、四元数 24~26 bit。
  与同场景 PLY 相比细节略有差异，这是格式本身的取舍。
- 不透明度 >1（v3）会被截断到 1，因为渲染器按 [0,1] 处理 alpha。
