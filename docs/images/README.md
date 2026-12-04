# `docs/images/` 里的图是什么（以及**不是什么**）

## 一句话

这些是**合成示意图** ✓ —— **不是车机屏摄** ✗。

本项目**已经在真车上做过只读核对** ✓（2026-11-27、2026-11-30 与 2026-12-04 三轮；ENET 已接入，
证据见 [`../handoff.md`](../handoff.md) §0/§10 与 [`../porting-notes.md`](../porting-notes.md)），
但**安装与投屏验收还没做完** ✗ ⇒ 目前**没有任何真实屏摄** ✗。
这里给的图是为了让人**看清界面长什么样、会显示哪些字**，
出图过程全部可复现 ✓（脚本在仓库里 ✓）。

## 四张图

| 文件 | 内容 | 其中真实的部分 ✓ | 不真实的部分 ✗ |
|---|---|---|---|
| `pairing-qr.png` | 配对二维码单独大图（可直接扫） | 位图由 `apps/hicar7_app/src/qr_display.js` + `qrcodegen` **算出来** ✓（424×424 px、45 模块、含静区 53、载荷 108 字节 ✓） | 载荷里的 MAC / PIN / 车型编号是**示例值** ✗（真车用自身值 ✓）|
| `screen-pairing.png` | 配对界面（1920×720） | 二维码同上 ✓；文案 `WAITING FOR PHONE` 取自 `src/app.js` 运行期字符串 ✓；提示句与 `HiCar` 标题取自 RHMI `en_US.json` ✓；结构（title+status+hint）取自 `package/rhmiData/uiDescriptions/ID7/uiDescription.json` ✓ | 整体版式、配色、字号都是画出来的 ✗ |
| `screen-idle.png` | 未连接（服务未起） | `RECEIVER NOT RUNNING` / `NOT CONNECTED` / `STOPPED` / `CONNECTING` 等**都是应用真实字符串** ✓；无线三态标签 `WIRELESS (no takeover)` / `WIRELESS TAKEOVER - CarPlay paused` 也是真实的 ✓ | 同上 ✗ |
| `screen-connecting.png` | 连接中 + 画质档说明 | `CONNECTING` ✓；`--video 1920 720 60` 是我们**真的支持**的档位 ✓（默认仍是 `1280×720@30` ✓）| 同上；且该档**未实机验证** ✗ |

每张图的右下角都印着 `ILLUSTRATION (composed) - not an on-car screenshot` ✓ —— 就是为了**不让人误当成屏摄** ✗。

## 怎么复现

```sh
node tools/app/render-qr-bitmap.js     # ① 用应用自己的渲染路径出真实二维码位图
python tools/app/gen-effect-images.py  # ② 合成 PNG 到 docs/images/
```

① 只依赖仓库里的 `src/qr_display.js` 与 `src/qrcodegen.js` ✓；② 需要 Pillow ✓
（工作区自带的 Python 就有 ✓）。两步之间的中间产物放在**仓库内的 `build/effect-images/`** ✓
（**不要**用系统临时目录 ✗：node 与 python 可能分处 WSL 与 Windows，会各写各的 ✓ —— 这个坑实测踩过一次 ✓）。

## 什么时候能有**真**图

车机接入后，按 `../on-car-runbook.md` §7 走完验收 ✓，届时可以：
- 在车机上截图（中控屏实拍或 HMI 截图）✓；
- 以及拍下 **1920×720@60 档**的真实帧率/温度证据 ✓（§2 判据 ✓）。

在那之前，请不要把这里的图当作"程序已经在车上跑起来了"的证据 ✗。
