# M3 硬解解码器（VA-API）— 设计与 ABI 年代问题

> 结论前提（M0 实测）：车机有 `/dev/dri/renderD128`、`libva.so.1`(1.9900.0) + `libva-drm`、
> Intel `iHD_drv_video.so`（Apollo Lake / Gen9）、MSDK `libmfxhw64*`；**没有任何 libva 开发头文件**。

## 1. 路线

`H.264 访问单元 → Annex-B 切 NAL → 填 VA 参数缓冲 → VA 解码 → NV12 读回 → 写进帧文件`

分三层，每层都能离车验证：

| 层 | 文件 | 状态 |
|---|---|---|
| H.264 解析（切 NAL / 去防竞争 / SPS / PPS id） | `src/media/h264_nal.{h,cpp}` | ✅ 8 个用例（构造已知 SPS 断言尺寸/字段） |
| VA-API 动态绑定（dlopen + 可注入函数表） | `src/media/va_api.{h,cpp}` | ✅ 5 个用例（缺库/缺符号可定位、注入表驱动生命周期、结构体尺寸） |
| 解码器本体（参数缓冲 + 表面池 + NV12 读回） | `src/media/vaapi_decoder.cpp` + `src/media/va_h264_types.h` | ✅ 6 个用例（假表驱动） |
| 接进通路 | `--serve --decode [--drm <path>]` → `PipelineVideoSink` | ✅ 已验证降级路径 |

**接线方式**：`--serve --decode`（默认关闭）。打开时若打不开 DRM 或 libva 缺失，服务**打印精确原因并继续**
（`hicar7-recv: --decode：打不开 /dev/dri/renderD128（No such file or directory）——本次不解码`），
摘要里 `decoder` 仍如实写 `absent`——**不静默降级、不假装出画面**。

**已验证**（离车，本机无 libva/DRM）：
- `--serve --decode --relisten --port 41000` → 打印上述原因 → `serving on …`，摘要 `decoder:"absent"` ✓
- `--serve`（默认）→ 与接线前**完全一致** ✓
- 6 个解码器用例：初始化序列（profile/entrypoint/尺寸/表面数）、每帧 3 个缓冲及其类型与**结构体尺寸**、
  **按 pitch 而非 width 拷 NV12**、第二帧 `RefPicList0[0]` 指向上帧表面（表面池轮转）、
  `vaRenderPicture` 失败时错误里带 `VAStatus` 文本、不支持的 SPS（4:4:4）被明确拒绝、无 SPS 时报错。

**已知限制**（写在头文件里，也会在车上验证时复核）：只支持 4:2:0 / 8bit / 帧编码 / 无加权预测 / 无 FMO /
无 scaling list；DPB 简化成"P 帧只参考上一帧"；不做 B 帧重排。

**为什么 `dlopen` 而不是链接**：交叉编译环境没有 libva 头/库；车机上的 `.so.1` 也不能作为链接期依赖。
函数表放在**可注入**的结构里，于是解码逻辑能在没有 GPU 的机器上被假表完整测到。

## 2. **ABI 年代问题（本次最重要的发现）**

权威来源：intel/libva / 上游 vaapi 的 `va/va.h`（MIT）。**master 已把 H.264 解码结构体并入 `va.h`**，
单独取 `va/va_dec_h264.h` 会 404（该文件在新版已不存在）。

车机是 **SONAME `libva.so.1`（1.x ABI 世代）**，而新版头文件给若干结构体加了 `va_reserved[]` 填充，
两代布局**不一样**：

| 结构体 | 1.x（车机这一代） | 新版 | 我们的选择 |
|---|---|---|---|
| `VAImageFormat` | 32 字节 | 32 字节 | 32 ✅ 两代一致 |
| `VAImage` | 尾部 `int32_t palette[16]` → **152 字节** | 尾部 `uint32_t va_reserved[4]` → **104 字节** | **取超集 152** |
| `VAPictureH264` | 20 字节（无填充） | +`va_reserved[4]` → 36 字节 | 待转写：**取超集** |
| `VAPictureParameterBufferH264` / `VASliceParameterBufferH264` | 无尾部填充 | 有 | 待转写：**取超集** |

**规则**：结构体**比驱动需要的更大是安全的**（驱动只读它认识的字段），**更小才会被读越界**。
所以一律取两代的**超集**，并把整块内存清零。

**还发现**：`VAImage.buf` 在**第三位**（`image_id`, `format`, `buf`, …），不在末尾——手写布局必错。

参照头文件已存在**仓库之外**：`~/.cache/hicar7-ref/{va.h,extracted-h264-structs.txt}`（含三个结构体的骨架，供转写）。

## 3. 上车时要补的两项实证（我做不到的部分）

1. **有没有头文件**：`ls -l /usr/include/va/` —— 若车机自带 va 头，直接以它为准（比超集猜测更好）；
2. **解码真跑一遍**：用真 H.264 码流调一次 `vaCreateConfig(VAProfileH264*)` +
   `vaCreateContext` + 一次解码；若布局不匹配，驱动通常返回参数错误或输出垃圾——
   届时按上面的超集规则与头文件核对。

## 4. 下一步（顺序）

1. `vaapi_decoder`：转写两个 H.264 参数缓冲（照 `extracted-h264-structs.txt` 的超集）+
   slice header 解析（`first_mb_in_slice`/`slice_type`/`pps_id`/`frame_num`/`pic_order_cnt`…）；
2. 表面池 + `vaDeriveImage` 读回 NV12（**按 pitch 拷成紧凑 stride**：`pitches[0]` 常大于宽度）；
3. 错误映射：每个 VA 调用失败都带上 `vaErrorStr` 文本 + 参数上下文；
4. 接进 `media::VideoPipeline`，用手工构造的码流做离车验证（假表：验证调用序列与拷贝逻辑）；
5. 之后是 **M6 音频**（`libasound` 动态加载 → `pcmC0D0p`/`D1p`）。
