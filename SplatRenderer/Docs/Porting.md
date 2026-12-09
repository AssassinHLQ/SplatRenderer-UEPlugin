# UE 5.8 / 5.9 移植说明

本插件的渲染核心原本针对 UE 5.7 编写。本文记录把它迁到 5.8 / 5.9 时**实际需要改动**的地方，
以及新版本引擎再变化时该怎么加分支。

---

## 1. 已经处理的差异

### 1.1 `FVertexFactoryType::SupportsPrimitiveIdStream()` → `HasFlags(SupportsGPUScene)`

5.9 把 `EVertexFactoryFlags::SupportsPrimitiveIdStream` 标为废弃，改用 `SupportsGPUScene`，
同时移除了 `FVertexFactoryType::SupportsPrimitiveIdStream()` 方法。

`GaussianSplatVertexFactory.cpp` 里两处都用 `SPLATRENDERER_UE_AT_LEAST(5, 9)` 分支：

```cpp
#if SPLATRENDERER_UE_AT_LEAST(5, 9)
	const bool bTypeSupportsGPUScene = Type->HasFlags(EVertexFactoryFlags::SupportsGPUScene);
#else
	const bool bTypeSupportsGPUScene = Type->SupportsPrimitiveIdStream();
#endif
```

### 1.2 `FZipArchiveReader` 从 `Core` 迁到 `FileUtilities` 模块

`.sog` 是 zip 包，导入端需要 `FZipArchiveReader`。

- 头文件：`#if __has_include("FileUtilities/ZipArchiveReader.h")` 选择新路径，否则退回
  `Misc/ZipArchiveReader.h`；
- 模块依赖：`SplatRendererEditor.Build.cs` 里探测
  `<Engine>/Source/Developer/FileUtilities` 是否存在，存在才添加 `FileUtilities` 依赖。

这样 5.8（旧位置）和 5.9（新模块）都能编。

### 1.3 引擎共享 PCH 变薄，私有头文件缺少 include

5.8/5.9 精简了 SharedPCH，原本「碰巧」可见的 RHI / Shader / RenderGraph 头不再自动带入，
导致 `GSDispatchHelper.h`（签名里用 `FRHIShaderResourceView`）之类的私有头直接报错。

处理方式是在 `SplatRendererCore.Build.cs` 里声明模块 PCH：

```csharp
PrivatePCHHeaderFile = "Private/SplatRendererCorePCH.h";
```

`SplatRendererCorePCH.h` 一次性列全 RHI、Shader、RenderGraph、SceneView 等常用头，
UBT 会把它强制包含进模块的每个翻译单元。上游源码因此不需要改动。

同时把几个**公共头**补成自包含（这是正确的做法，不该依赖 PCH）：

| 头文件 | 补的 include |
| --- | --- |
| `GaussianSplatVertexFactory.h` | `VertexFactory.h`, `RHI.h` |
| `GaussianSplatResource.h` | `RHI.h`, `RHIResources.h`, `RenderGraphUtils.h` |
| `GaussianSplatInterface.h` | `RHI.h`, `RHIResources.h`, `SceneView.h`, `Math/BoxSphereBounds.h` |
| `GaussianSplatClipping.h` | `Math/OrientedBox.h` |

### 1.4 UHT 规则收紧

- 引擎模块 / 可分发插件里，暴露给编辑器或蓝图的属性**必须**写 `Category`；
- 反过来，没有暴露说明符的属性**不能**写 `Category`（否则 `-WarningsAsErrors` 下报错）；
- 头文件**基名**不能与引擎插件冲突：5.9 自带 `Engine/Plugins/GaussianSplat`，其中已有
  `GaussianSplatComponent.h` / `GaussianSplatFactory.h` / `GaussianSplatActorFactory.h` 等，
  所以本插件的对应文件改名为 `CSGaussianComponent.h` 等；
- `Actor` 类必须以 `A` 开头（`ACSGaussianClippingVolume`），否则 UHT 直接报前缀错误；
- 实现模块的文件必须以模块同名头文件开头（`SplatRendererModule.cpp` → `SplatRendererModule.h`）。

---

## 2. 新增版本分支的方法

`Source/SplatRendererCore/Public/SplatRendererCompat.h` 提供：

```cpp
#define SPLATRENDERER_UE_AT_LEAST(Major, Minor) \
	(ENGINE_MAJOR_VERSION > (Major) || (ENGINE_MAJOR_VERSION == (Major) && ENGINE_MINOR_VERSION >= (Minor)))
```

遇到新版本 API 变化时：

```cpp
#if SPLATRENDERER_UE_AT_LEAST(5, 10)
	// 新写法
#else
	// 旧写法
#endif
```

渲染器里最容易随版本变化的点，按经验排序：

1. `EncodeGBufferToMRT` / `FGBufferData` 字段（`GSplatComposition.usf`）；
2. Substrate 的 `PackSubstrateOut` 与 `SUBSTRATE_*` 宏（同一文件里已有一组
   `#if SUBSTRATE_BASE_PASS_MRT_OUTPUT_COUNT != 3 #error` 的「哨兵」检查，用来提前发现变化）；
3. `FSceneViewExtensionBase` 的回调签名（`PostRenderBasePassDeferred_RenderThread` 等）；
4. `FVertexFactoryType` 的标志位与 `Supports*()` 查询；
5. `FRDGBuffer` 间接参数结构（`FRHIDispatchIndirectParameters` / `FRHIDrawIndirectParameters`）。

好消息是：渲染器对引擎的依赖集中在 GBuffer 写入与阴影 mesh batch 两处，其余都是 RDG 常规用法。

---

## 3. 模块与符号重命名对照

| 上游 StarLightGS | 本项目 |
| --- | --- |
| 模块 `GaussiansRenderer` | `SplatRendererCore` |
| 模块 `Gaussians` | `SplatRenderer` |
| 模块 `GaussiansEditor` | `SplatRendererEditor` |
| `GAUSSIANS_API` / `GAUSSIANS_RENDERER_API` / `GAUSSIANSEDITOR_API` | `SPLATRENDERER_API` / `SPLATRENDERERCORE_API` / `SPLATRENDEREREDITOR_API` |
| `UGSplatAsset` | `UCSGaussianSplatAsset` |
| `UGSplatImportData` | `UCSGaussianSplatImportData` |
| `UGaussianSplatComponent` | `UCSGaussianComponent` |
| `AGaussianSplatClippingVolume` | `ACSGaussianClippingVolume` |
| 着色器虚路径 `/Plugin/StarLightGS` | `/Plugin/SplatRenderer` |
| GameplayTag `StarLightGS.ClippingVolumes.Default` | `SplatRenderer.ClippingVolumes.Default` |

`Config/DefaultSplatRenderer.ini` 用 CoreRedirects 兼容旧资产：`/Script/Gaussians*` 包、
旧类名、以及 `/StarLightGS` 内容挂载点都会重定向到新位置。

---

## 4. 构建步骤

```powershell
# 分发包
powershell -ExecutionPolicy Bypass -File Scripts\BuildPlugin_5.9.ps1 -EngineRoot "D:\GAME\UE_5.9"

# 5.8
powershell -ExecutionPolicy Bypass -File Scripts\BuildPlugin_5.8.ps1 -EngineRoot "D:\GAME\UE_5.8"
```

产物目录：`_build/SplatRenderer_<EngineName>/`，内部是一个可直接放进 `Plugins/` 的
`SplatRenderer` 文件夹（含 `Binaries/Win64/UnrealEditor-SplatRenderer*.dll`）。

### 编译通过后的自检

```
UnrealEditor-Cmd.exe <Project>.uproject -nullrhi -unattended -nosplash ^
  -ExecCmds="Splat.TestSog D:/path/to/scene.sog; quit" -log
```

日志里应出现 `--- SOG decode report ---` 段，且 splats 数与文件一致、无非有限值告警。

---

## 5. 验证状态

| 项目 | 5.9 | 5.8 |
| --- | --- | --- |
| `BuildPlugin` 编译 | 通过（本机 D:\GAME\UE_5.9） | 未实测（本机未安装 5.8） |
| SOG 解码（离线对拍 libwebp） | 17/17 | 与引擎版本无关 |
| `Splat.TestSog` 引擎内自检 | 通过 | 待测 |
| 重打光 / 阴影视觉验收 | 需在编辑器中确认 | 同左 |

5.8 的支持是**代码层面**的（版本分支 + 模块探测）。若 5.8 编译时出现新的 API 变化，
按第 2 节加 `SPLATRENDERER_UE_AT_LEAST(5, 9)` / `(5, 8)` 分支即可，不必改动渲染逻辑。
