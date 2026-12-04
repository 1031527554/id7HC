# Third-party notices

本项目（hicar7）**派生自 OpenHC**，因此以 **GPL-3.0-only** 分发；完整许可文本见 `LICENSE`
（随每个发布包也各带一份 `LICENSE`）。

> **先看清发布边界**：本仓库**只发布源码与文档**。下表里凡写"只读参考"的条目，指的是
> `src/**`（6 个上游克隆）与 `oracle/**`（协议向量取证工作区）—— 它们**不随本仓库发布**。
> 各自的许可、钉住的 commit 与克隆命令见 [`docs/publishing.md`](docs/publishing.md)。

| 来源 | 位置 | 许可 | 说明 |
|---|---|---|---|
| **OpenHC**（Kotlin HiCar 车机端实现）<br>https://github.com/GGBondLab/OpenHC | 派生进 `native/hicar7-recv/src/**`、`apps/hicar7_app/src/**`、`docs/**` | **GPL-3.0-only** | 协议与行为按它移植；**每个移植文件都带 SPDX 头并写明对应的上游文件**。上游仓库在本仓库里只作为只读参考（`src/OpenHC`，commit `5acc74f`，0 改动，**不随本仓库发布**）。 |
| **Nayuki qrcodegen**<br>https://www.nayuki.io/page/qr-code-generator-library | `apps/hicar7_app/src/qrcodegen.js`（**逐字节原样 vendor**） | **MIT** | 版权与许可声明**完整保留在文件内**（文件头 1–16 行即完整 MIT 条款，含 `Copyright (c) Project Nayuki. (MIT License)`）✓ —— 符合 MIT 的"保留声明"要求。 |
| **`idrive7-apps` 的渲染器客户端**<br>https://github.com/cauliflowermossgrape/idrive7-apps 的 `kit/runtime/renderd.js`<br>（文件自己的注释把作者记作 "IterioDev"；`LICENSE` 版权行与 remote 都是 `cauliflowermossgrape` —— 同一份 MIT 代码） | `apps/hicar7_app/lib/mgu_render_client.js`（**上游代码 + 我们的修改**，见下节） | **MIT**（`Copyright (c) 2026 cauliflowermossgrape`，另有 2026 小白151 的中文翻译署名） | 这是该文件的**真正源头**：`idrive7-apps/LICENSE` 就是 MIT，文件自己的头也写着 "From IterioDev's kit renderd.js (idrive7-apps kit/runtime/renderd.js, MIT, Copyright (c) 2026 cauliflowermossgrape, with IterioDev's touch and pictures)"。 |
| **MGU Store / mgu-deploy**（打包与安装体系）<br>https://github.com/robertnisipeanu/mgu-store | ① 包格式：我们只产出**面向它格式**的包（`mgu-repo.json` / `catalog.json` / `component.json` —— 纯数据 ✓，不构成链接或合并）；② `apps/hicar7_app/lib/mgu_render_client.js` 的**直接上游** | **GPL-3.0-or-later** | `src/mgu-store` 仅作**只读参考**（commit `92de68e`，0 改动，**不随本仓库发布**）。mgu-store 自己那份 `THIRD_PARTY_NOTICES.md` 明确把 `native/mgu-render/js/mgu_render_client.js` 与 `apps/robertn_store/lib/mgu_render_client.js` 列为 **MIT**（"keep their own licenses"），而 mgu-store 的**自有代码**是 GPL-3.0-or-later。两种理解都允许我们以 GPL-3.0-only 分发本仓库 ✓。 |
| **文泉驿正黑 WenQuanYi Zen Hei**<br>https://wenq.org/ （Ubuntu 包 `fonts-wqy-zenhei`） | `apps/hicar7_app/src/cjk_font.js` —— **字形位图**由 `tools/app/gen-cjk-glyphs.py` 从该字体**生成**（16×16 点阵，**621 个字**：34 个界面用字 + 服务日志字符串字面量里出现的全部中文；清单 `src/cjk_chars.json`） | **GPL-2.0 或更新，附字体例外（Font Exception）** | 字体例外**明确允许**把字形嵌入程序 ✓；我们**只提交生成的点阵表**（约 65 KB）与来源说明，**不提交字体文件本身** ✗。生成器、用字清单与覆盖门禁（`tools/app/check-cjk-coverage.js`）一并留在仓库里 ✓（改文案/日志后必须重跑 ✓）。 |

## `apps/hicar7_app/lib/mgu_render_client.js` —— 来源、许可、改了什么

**结论（不含糊版）**：这个文件**不是"上游原样 vendored"** ✗。它是 **IterioDev 的 MIT 代码**，
经 **mgu-store** 继续开发之后，**我们又在 mgu-store 那一版的基础上改过**的一版。
**许可 = MIT**（文件头声明 + 两个上游各自的第三方声明都指向 MIT）。

### 血缘（每一跳都有字节证据）

1. **源头** `idrive7-apps` 的 `kit/runtime/renderd.js` —— **MIT**，`Copyright (c) 2026 cauliflowermossgrape`
   （`src/idrive7-apps/LICENSE:1-4`）。同一 checkout 里另有 `kit/renderd/js/mgu_render_client.js`（**21,711 B**）。
2. **中转** mgu-store 把它收成 `native/mgu-render/js/mgu_render_client.js`，并**继续加功能**
   （`fingers` / `controllerHold` / `videoNv12` / `alive()` / `_grabMsg()` 等；
   `git -C src/mgu-store log -S controllerHold` 可见是 mgu-store 的提交加上去的）。
   mgu-store 固钉版（commit `92de68e`）：**24,860 B / sha256 `1ae7ec074243a62b411ef140cf3a5c3be6f7546ca369272b96d5394fb6c4d137`**
   —— `native/mgu-render/js/` 与 `apps/robertn_store/lib/` 那两份**逐字节相同**。
   mgu-store 的 `THIRD_PARTY_NOTICES.md` 把该文件列为 **MIT** ✓。
3. **我们的** `apps/hicar7_app/lib/mgu_render_client.js`：
   **24,085 B / sha256 `07965fb5b28db89713e6b236ffa340eb8c94a8494e4045fcb7b4e4081d0f3968`**。
   与第 2 步的固钉版**逐字节不同**（`git diff --no-index --numstat` 报 **18 insertions / 48 deletions**）
   ⇒ **我们改过它** ✗ —— 文档里过去写的"24,085 B + 原样 + 标的却是上游的产物"是把两件事混在了一起。

### 我们改了什么（mgu-store 固钉版 → 我们的副本）

- `msg()`：去掉 `PAD` 预分配表与手写补齐循环，改用 `Buffer.alloc`，长度字段写成 `b.length - 8`；
- **删掉 `_send(type, parts)` 这条批量写路径**（`cork`/`uncork` 多段写 + 文件分片写）：
  `palette()`、`pixels()`、`_sendVideo()`、`_ensureAtlas()`、`_ensureRamp()`、`_ensureLayer()`、
  `_sendImage()`、`frameWords()` 全部改走 `_write(msg(...))`；
- `premultiply()`：去掉 `a === 255` / `a === 0` 两个快速分支，统一走通用公式；
- `wantMode`：`opts.mode === undefined ? 'layer' : opts.mode` → `opts.mode || 'layer'`，并删掉两处 `if (this.wantMode)` 守卫；
- 几处 12 字节头部：`Buffer.allocUnsafe` → `Buffer.alloc`。

**性质**：全是**简化 / 去优化**（去掉批量写），**不改协议** —— `mgu-render/1` 的消息号、
字段与顺序一个都没动，也**没有**新增任何授权限制或再许可条款。

### 许可怎么落地

- 文件**自带的 MIT 声明（`Copyright (c) 2026 cauliflowermossgrape`）保留在文件头** ✓；
- MIT 要求"版权声明与许可声明随副本一起给出" ⇒ **完整 MIT 文本见本文末
  § MIT（IterioDev / cauliflowermossgrape）**，并**随应用包内的 `NOTICE` 一起给出** ✓
  （应用包的 `NOTICE` 是自足的，不依赖仓库里是否还有别的文件）；
- mgu-store 那一段所涉的 GPL-3.0-or-later 与我们的 GPL-3.0-only **兼容**
  （GPL-3.0-or-later 允许接收方按 GPL-3.0 使用）✓，本仓库整体仍以 **GPL-3.0-only** 分发 ✓。

### 怎么自己复核（只读，不改任何文件）

```powershell
git -C src/mgu-store rev-parse HEAD                                     # 92de68e...
Get-FileHash apps/hicar7_app/lib/mgu_render_client.js -Algorithm SHA256 # 07965FB5...
Get-FileHash src/mgu-store/native/mgu-render/js/mgu_render_client.js -Algorithm SHA256 # 1AE7EC07...
git diff --no-index --numstat -- src/mgu-store/native/mgu-render/js/mgu_render_client.js apps/hicar7_app/lib/mgu_render_client.js
```

## 怎么核对上面每一条

- 移植来源：任一 `native/hicar7-recv/src/**` 文件开头的 `// 派生自 OpenHC (GPL-3.0-only) <上游路径>` 注释。
- vendored 的 MIT 文件：`apps/hicar7_app/src/qrcodegen.js` 文件头 1–16 行即完整 MIT 声明。
- 渲染器客户端：见上节末尾那 4 条命令（字节、sha256、逐行差一次看全）。
- 上游零改动：`git -C src/OpenHC status --porcelain`、`git -C src/mgu-store status --porcelain` 均为空。

## 已知的后续加固项

- ~~把 qrcodegen 的 MIT 文本单独落一份文件~~ → **已在本文件末尾给全** ✓
  （渲染器客户端的 MIT 文本同样在末尾 ✓）。如果将来要做 mgu-store 那样的 `LICENSES.txt` 合集，
  把末尾这两段抽出去即可。

---

## MIT（Project Nayuki / qrcodegen）

`apps/hicar7_app/src/qrcodegen.js` 文件头已含完整条款，此处留索引：
`Copyright (c) Project Nayuki. (MIT License)` —— 见该文件 1–16 行。

## MIT（IterioDev / cauliflowermossgrape）

适用于 `apps/hicar7_app/lib/mgu_render_client.js`（源头：`idrive7-apps` `kit/runtime/renderd.js`）。
文本取自 `src/idrive7-apps/LICENSE`（MIT），版权行原样保留：

```
MIT License

Copyright (c) 2026 cauliflowermossgrape
Copyright (c) 2026 小白151 (GitHub: JackieZ123430), Chinese translation

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

> 注：`src/idrive7-apps/LICENSE` 第 4 行的中文翻译署名属于该上游仓库整体；
> 我们 vendor 的 `mgu_render_client.js` 只体现出 `cauliflowermossgrape` 的英文原文代码。
> 为稳妥起见两行版权都原样保留。
