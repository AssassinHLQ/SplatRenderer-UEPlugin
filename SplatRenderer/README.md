# Splat Renderer 2.0 — UE 5.8 / 5.9 高斯泼溅插件

面向 Unreal Engine 5.8 / 5.9 的 3D 高斯泼溅（Gaussian Splatting）渲染插件。它在
**SplatRenderer** 的插件形态与运行时 API 基础上，换用 **StarLightGS** 的渲染核心，
并新增 **SOG 压缩格式导入**。

一句话：**SplatRenderer 的用法定下来，StarLightGS 的渲染能力装进去，再多一条 SOG 的导入路径。**

---

## 1. 特性

| 能力 | 说明 |
| --- | --- |
| PLY 导入 | 标准 3DGS 训练输出，含可选法线 / metallic-roughness（重打光所需） |
| **SOG 导入** | `.sog` 单文件包或 `meta.json` 目录，支持 v2 / v3，见 [Docs/SOG.md](Docs/SOG.md) |
| **SPZ 导入（新增）** | Niantic Spatial `.spz` v2/v3（gzip、int24 定点位置、smallest-three 四元数） |
| **KSPLAT 导入（新增）** | GaussianSplats3D `.ksplat`，压缩模式 0/1/2 |
| **LCC / LCC2 导入（新增）** | Lixel CyberColor 分层包，可按层导入，见 [Docs/Formats.md](Docs/Formats.md) |
| **SSPROJ 导入（新增）** | SuperSplat 工程包（zip + PLY 资源） |
| **亿级流式 + LOD（新增）** | `.gsp` 八叉树流式包，每块独立 LOD 链，按预算常驻，见 [Docs/Streaming.md](Docs/Streaming.md) |
| **碰撞生成（新增）** | 体素化 → 外部封口 / 地面填充 / 胶囊掏空 → 表面网格，参数与 splat-transform 对齐，见 [Docs/Collision.md](Docs/Collision.md) |
| **重打光** | 泼溅写入 UE 的 GBuffer，由引擎光照管线照亮，支持 Substrate |
| **原生阴影投射** | 无需代理网格，泼溅可直接把阴影投到网格与其它泼溅上 |
| 混合场景 | 泼溅参与屏幕空间反射；接受 Lumen 间接光与网格阴影 |
| 裁剪体积 | Box / Sphere，四种内外裁剪模式，按 GameplayTag 归属 |
| PLY 导出 | 支持回写原始坐标系或 UE 坐标系 |
| 大场景 | HZB 视锥剔除 + GPU Radix 排序，百万级泼溅可实时 |

渲染相关的 Console Variables（`r.Gaussians.*`）与上游一致，见第 9 节。

---

## 2. 与两个上游项目的关系

| 上游 | 继承的部分 |
| --- | --- |
| `SplatRenderer-UEPlugin` (Dazai Studio, 仅 5.5 二进制) | 插件形态与命名、`CS*` 运行时类型、内容挂载点、导入/导出工作流 |
| `starlightgs` (CoSTAR National Lab, MIT) | 完整渲染器源码：GBuffer 注入式重打光、原生阴影、裁剪、HZB 剔除、GPU 排序 |

因为原 SplatRenderer 只发布编译好的 DLL（无源码），无法直接重编译到 5.8/5.9，
所以本项目的做法是：**保留它的对外形态，用可编译的 StarLightGS 渲染器作为内核**。
两个上游的模块名通过 `Config/DefaultSplatRenderer.ini` 里的 CoreRedirects 兼容。

> 说明：原插件的 `.gsd` 4DGS 序列播放**没有**被移植——该格式未公开，二进制也未提供
> 符号信息。需要 4DGS 时，请把序列逐帧导出为 PLY/SOG 后按帧资源使用（见第 11 节）。

模块划分：

```
SplatRenderer/
├── SplatRenderer.uplugin
├── Config/                     # CoreRedirects + GameplayTag 定义
├── Content/                    # 阴影材质、调试资产
├── Shaders/                    # GSCompute.usf / GSplatCulling.usf / GSplatComposition.usf ...
├── Resources/
├── Scripts/                    # BuildPlugin_5.8.ps1 / BuildPlugin_5.9.ps1
├── Docs/
└── Source/
    ├── SplatRendererCore/      # 渲染器：ViewExtension、Rasterize/Composite、排序、剔除、HZB
    ├── SplatRenderer/          # 运行时：资产、组件、Actor、裁剪体积、WorldSubsystem
    ├── SplatRendererEditor/    # 编辑器：工厂、导入/导出窗口、SOG 读取器、WebP 解码器
    └── ThirdParty/happly/      # PLY 解析
```

---

## 3. 环境要求

- Unreal Engine **5.8** 或 **5.9**（Windows x64）
- Visual Studio 2022 及以上（含 C++ 游戏开发工作负载）
- 显卡：支持 SM6 的 DX12 设备（重打光依赖延迟渲染 GBuffer；阴影投射依赖 Virtual Shadow Maps）

## 4. 构建

源码插件需要随工程一起编译：

```powershell
# 方式一：拷进工程后编译
Copy-Item SplatRenderer <YourProject>\Plugins\SplatRenderer -Recurse
# 右键 .uproject → Generate Visual Studio project files（5.8 起为 .slnx）→ 编译

# 方式二：命令行打包成可直接分发的二进制插件
powershell -ExecutionPolicy Bypass -File Scripts\BuildPlugin_5.9.ps1 -EngineRoot "D:\GAME\UE_5.9"
# 产物：_build/SplatRenderer_UE_5.9
```

`Scripts\BuildPlugin_5.8.ps1` 用法相同，只换 `-EngineRoot`。

## 5. 快速开始

1. 启用插件：编辑 → 插件 → 搜索 **泼溅渲染器** → 勾选 → 重启。
2. 导入：内容浏览器 → 导入，选择 `.ply` / `.sog` / `.spz` / `.ksplat` / `.lcc` / `.lcc2` / `.ssproj`。
   弹出的窗口里，不懂的选项全部保持默认，直接点「导入」。
3. 摆放：把导入出来的「泼溅模型」资产直接拖进视口，或给 Actor 添加
   「泼溅模型」组件。
4. 重打光：若资产带法线与 metallic/roughness，会自动被场景灯光照亮；
   否则仍可正常显示，只是不受光照影响。

## 5.1 亿级场景：流式加载与 LOD

单个资产必须整份装进内存和显存，几百万泼溅还行，上亿就不行了。流式包把场景切成
八叉树块，每块自带 1/1、1/2、1/4 … 的 LOD 链，运行时只保留相机看得清的那部分：

```
Splat.BuildStreamPack D:/captures/big.ply D:/captures/big.gsp
```

产出 `.gsp` 后，给 Actor 加 **Gaussian Stream Component**，把 `PackPath` 指过去即可。
默认预算 300 万泼溅，即一亿点场景常驻约 3%。`r.Gaussians.MaxSplats` 需要调到不低于预算。

包格式、打包算法、LOD 判据与预算策略见 [Docs/Streaming.md](Docs/Streaming.md)；
各格式的能力与限制见 [Docs/Formats.md](Docs/Formats.md)。

## 6. SOG 导入

`.sog` 是把量化后的泼溅属性打包成一组**无损 WebP** 图片再加一份 `meta.json` 的容器，
体积通常只有同场景 PLY 的 1/15 ~ 1/20。

- 支持 **v2**（26 bit smallest-three 四元数、`opacity = a/255`）与 **v3**
  （24 bit 指数映射四元数、`opacity = (a/204)²`，可 >1）。
- `.sog` 单文件（zip stored）与解包后的目录都支持。
- 解码由插件自带的 `WebPLite`（约 900 行、零第三方依赖的 VP8L 解码器）完成，
  已与 libwebp 逐字节对齐验证（17/17 张图，含 280 万泼溅的真实样例）。
- 高阶 SH（`shN`）与 blind data 会被解析但不导入——渲染器只用 DC 项。

**关于重打光**：SOG 规范不存储法线，所以 SOG 导入默认是**不参与光照**的。导入对话框里
勾选 **Estimate Normals (SOG)** 会用「泼溅椭球最薄轴」估算一个法线并自动填充
metallic/roughness 默认值，从而让 SOG 资产也能被照亮。这是近似解：想要正确的重打光，
请用支持法线的训练管线（如 GS-IR）产出 PLY 再导入。

细节、字段对照与限制见 [Docs/SOG.md](Docs/SOG.md)。

## 7. 重打光与阴影

重打光的做法是把泼溅光栅化进 UE 的 GBuffer（BaseColor / Normal / Depth+MR / Velocity），
之后完全交给引擎的延迟光照与后处理，因此：

- 泼溅会自动接受所有内置灯光类型、网格投下的阴影、Lumen 间接光；
- 代价是重打光的泼溅必须当作**不透明**几何处理，边缘可能出现瑕疵，
  可用 `r.Gaussians.AlphaCutoff` 调整；
- 泼溅不写入 Lumen 场景，也不支持光追（含 MegaLights）。

阴影投射通过把泼溅几何作为 mesh batch 送进阴影管线实现，需要 Virtual Shadow Maps。
细节见 [Docs/Relighting.md](Docs/Relighting.md)。

## 8. 常用工作流

| 目标 | 做法 |
| --- | --- |
| 清理漂浮泼溅 | 用 Clipping Volume（Box/Sphere，四种模式）或 `r.Gaussians.OpacityThreshold` |
| 把裁剪结果固化成新资产 | 选中泼溅组件 → `Export Clipped Splat` |
| 导出给其它 DCC | 资产右键 → `Export PLY`，可选原始坐标系 |
| 只想要无光照泼溅 | `r.Gaussians.Relighting 0`，或导入时不要法线/MR |

## 8.5 编辑器命令

| 命令 | 用途 |
| --- | --- |
| `Splat.ImportSplat <file> [estimate-normals]` | 按内容浏览器同一条路径导入，打印统计 |
| `Splat.GenerateCollision <file> [Voxel=5] [Opacity=0.1] [Fill=…] [Carve=h,r] [Seed=…]` | 生成碰撞网格并做一次射线验证 |
| `Splat.BuildStreamPack <in> <out.gsp> [nodeSplats] [lods] [lccLod]` | 构建流式包 |
| `Splat.TestStream <pack.gsp> [budget]` | 校验包、打印 LOD 分布与选点结果 |
| `Splat.TestStreamComponent <pack.gsp> [budget]` | 生成真实流式组件并同步加载，验证常驻集合 |
| `Splat.GenerateSynthetic <splats> <out.ply>` | 生成合成 PLY，用于压测 |
| `Splat.TestSog <path>` / `Splat.ImportSog <path> [name]` | SOG 解码与导入自检 |

## 9. Console Variables

| CVar | 默认 | 说明 |
| --- | --- | --- |
| `r.Gaussians.MaxSplats` | `10000000` | 单视图渲染上限（天花板）。临时缓冲按**实际提交量**分配，所以调高它只抬高最坏情况，不会常驻占显存 |
| `r.Gaussians.Relighting` | `1` | 全局重打光开关 |
| `r.Gaussians.Shadows` | `1` | 全局阴影投射开关 |
| `r.Gaussians.AlphaCutoff` | `0.3` | 合成时的 alpha 阈值，减少边缘瑕疵 |
| `r.Gaussians.OpacityThreshold` | `0` | 丢弃低不透明度泼溅，提升性能 |
| `r.Gaussians.Debug.CullEveryFrame` | `0` | 每帧重算裁剪（调试） |
| `r.Gaussians.Debug.DisableViewExtension` | `0` | 关闭主视图泼溅渲染（调试阴影） |

`stat Gaussians` 查看提交/渲染数量与裁剪效率。

关于上限：改版后每帧的 `NDC/Conics/Color/Index/Depth` 等临时缓冲按视锥内实际泼溅数分配，
不再固定按上限分配。1000 万上限 + 2 万泼溅的场景，开销与 500 万上限时一样；只有真的往
屏幕上塞 1000 万时才付出 1000 万的代价（约 760 MB 临时缓冲 + 160 MB 排序 ping-pong）。
若显存吃紧，调低 `r.Gaussians.MaxSplats` 仍会硬性截断。

## 10. 版本支持与验证状态

| 项目 | 状态 |
| --- | --- |
| UE 5.9 编译与打包 | ✅ 本机实测 `BuildPlugin`，产出 3 个 DLL（Core / Runtime / Editor） |
| UE 5.8 | ⚠️ 同一套源码，`EngineVersion` 标为 5.8，差异点用 `SPLATRENDERER_UE_AT_LEAST()` 分支；**本机只有 5.9，未实机编译** |
| SOG 解码（离线） | ✅ 与 libwebp 1.4.0 逐字节一致，17/17 张图（含 2 个真实 `.sog` 的全部属性图） |
| SOG 引擎内解码 | ✅ 280 万泼溅 739 ms；615 万泼溅 1263 ms（`Splat.TestSog`） |
| SOG 资产导入 | ✅ 280 万泼溅 6.6 s（含存盘），重导入 1.4 s（`Splat.ImportSog`） |
| 法线估算 → 可重打光 | ✅ 重导入后 `normals=1 mr=1 relight=1`，估算出的法线为单位长度 |
| SPZ / KSPLAT / LCC / SSPROJ 导入 | ✅ 四种格式逐点核对夹具坐标/不透明度/包围盒，全部一致（`Splat.ImportSplat`） |
| 流式包构建 | ✅ 615 万 2.09 s（417 块 / 605 MB）；2000 万 9.23 s（1392 块 / 1.92 GB） |
| **亿级流式打包** | ✅ **1 亿泼溅 72 s**（5400 块 / 9.83 GB），全程不加载源文件，进程峰值 3.18 GB |
| 流式运行时 + LOD | ✅ 300 万预算收敛到 2,999,999 / 2,999,860；600 万预算下 615 万场景常驻 5,999,999（97.7%）；**1 亿场景常驻 360 块 / 5,999,941（6%）**；选点 0.03–0.77 ms，拉远后清零 |
| 上限 1000 万 | ✅ `r.Gaussians.MaxSplats` 默认改 10,000,000；临时缓冲改为按视锥内实际提交量分配，上限只抬最坏情况 |
| 重打光 / 阴影画面效果 | ⚠️ 编译期与数据链路通过；**视觉验收**需在编辑器里逐项确认 |

两张真实样例的实测（UE 5.9，`-nullrhi`，仅 CPU 侧）：

| 文件 | 泼溅数 | 属性图解码 | 说明 |
| --- | --- | --- | --- |
| `822c4060102a49288bae52930237dcdf.sog` | 2,809,101 | 739 ms | 43 MB，含 3 阶 SH（未导入） |
| `7162a88d99b94e2db5ec3ed5e378d6c4.sog` | 6,155,054 | 1,263 ms | 92 MB。**超过默认 `r.Gaussians.MaxSplats`（500 万）**，用这个资产前请把该 CVar 调到 700 万以上 |

5.8 已知需要分支的 API：`FVertexFactoryType::SupportsPrimitiveIdStream()` 在 5.9 被
`HasFlags(EVertexFactoryFlags::SupportsGPUScene)` 取代；`FZipArchiveReader` 从 `Core`
迁到了 `FileUtilities` 模块。两处都已用条件编译 / 模块探测处理，详见
[Docs/Porting.md](Docs/Porting.md)。

## 11. 已知限制

- **4DGS `.gsd` 未移植**：格式未公开。替代方案是把每帧存成独立 SOG/PLY 资产，
  用 Sequencer 逐帧换 `Gaussian Splat Asset`，或用蓝图按帧号切换。
- 重打光泼溅在不透明 GBuffer 中合成，半透明边缘会有瑕疵（受 `AlphaCutoff` 影响）。
- 泼溅不参与 Lumen 场景捕获与硬件光追。
- SOG 的 `shN` / blind data 未导入，因此 SOG 只保留 DC 颜色（无视角相关高光）。
- 裁剪体积目前要求父级 Actor 无非均匀缩放（上游已知问题）。
- 只支持 Windows x64（渲染器依赖 DX12 SM6 与 VSM）。

## 12. 许可

- 本项目源码：MIT。
- 渲染核心派生自 [starlightgs](https://github.com/CoSTAR-National-Lab/starlightgs)（MIT）。
- PLY 解析使用 [happly](https://github.com/nmwsharp/happly)（MIT）。
- 插件形态与命名参考 [SplatRenderer-UEPlugin](https://github.com/DazaiStudio/SplatRenderer-UEPlugin)（Apache-2.0）。
- `WebPLite` 为自研实现，无第三方依赖。
