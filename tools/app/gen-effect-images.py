#!/usr/bin/env python3
"""合成 `docs/images/` 里的界面示意图。

**诚实边界（重要）**：
- 这些是**合成示意图**，**不是车机屏摄** ✗ —— 本程序**从没在车上跑过**（车机未接入，见 docs/on-car-runbook.md）。
- 图里**真实**的部分：① 二维码位图由我们自己的 `apps/hicar7_app/src/qr_display.js` 生成 ✓（见 `tools/app/render-qr-bitmap.js`）；
  ② 界面文案取自 `apps/hicar7_app/src/app.js` 的运行期字符串（`RECEIVER NOT RUNNING` / `WAITING FOR PHONE` /
  `CONNECTING` / `NOT CONNECTED` / `STOPPED`）与 RHMI 的 `en_US.json`（`HiCar` / 提示句）✓；
  ③ 结构取自 `apps/hicar7_app/package/rhmiData/uiDescriptions/ID7/uiDescription.json`（title + status + hint）✓。
- 图里**不真实**的部分：整体版式、配色、字号都是这里画的 ✗；二维码载荷是**示例值** ✗。

跑法（两步；Pillow 用工作区自带的 Python 即可）：
    node tools/app/render-qr-bitmap.js          # 先出真实二维码位图
    python tools/app/gen-effect-images.py       # 再合成 PNG 到 docs/images/
"""
import json
import os
import sys
import tempfile

from PIL import Image, ImageDraw, ImageFont

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
# 与 tools/app/render-qr-bitmap.js 用**同一个**中间目录（仓库内 build/ ✓）：
# 出图是两步，node 可能在 WSL、python 在 Windows，用系统临时目录会各写各的 ✗（实测踩过 ✓）。
TMP = os.path.join(ROOT, "build", "effect-images")
OUT = os.path.join(ROOT, "docs", "images")

W, H = 1920, 720
BG, PANEL, LINE = (11, 15, 20), (18, 24, 32), (40, 52, 66)
FG, DIM = (232, 238, 245), (150, 164, 180)
ACCENT, WARN, OK = (0, 168, 255), (255, 176, 32), (60, 200, 120)


def font(size, bold=False):
    names = ["segoeuib.ttf", "arialbd.ttf"] if bold else []
    names += ["segoeui.ttf", "arial.ttf"]
    names += ["msyh.ttc", "simhei.ttf"]   # 中文示意图（本地出图用；不嵌入代码 ✗）
    for name in names:
        path = os.path.join(r"C:\Windows\Fonts", name)
        if os.path.exists(path):
            try:
                return ImageFont.truetype(path, size)
            except Exception:
                pass
    for path in ["/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf"]:
        if os.path.exists(path):
            try:
                return ImageFont.truetype(path, size)
            except Exception:
                pass
    return ImageFont.load_default()


def base_screen():
    img = Image.new("RGB", (W, H), BG)
    d = ImageDraw.Draw(img)
    d.rectangle([0, 0, W, 84], fill=PANEL)
    d.line([0, 84, W, 84], fill=LINE, width=2)
    d.text((48, 24), "HiCar", font=font(38, True), fill=FG)          # SID_HICAR7_TITLE
    d.text((W - 300, 30), "iDrive 7 / MGU", font=font(24), fill=DIM)
    d.text((W - 560, H - 40), "ILLUSTRATION (composed) - not an on-car screenshot",
           font=font(20), fill=(110, 122, 138))
    return img, d


def chip(d, xy, text, color):
    x, y = xy
    width = d.textlength(text, font=font(26, True)) + 44
    d.rounded_rectangle([x, y, x + width, y + 52], radius=26, outline=color, width=3, fill=PANEL)
    d.text((x + 22, y + 11), text, font=font(26, True), fill=color)


def screen_status(mode):
    img, d = base_screen()
    d.text((60, 150), "Receiver", font=font(30, True), fill=FG)
    if mode == "idle":
        chip(d, (60, 200), "接收服务未运行", WARN)
        lines = [
            "先在 Store 里启动 HiCar 接收服务，再用手机连接。",
            "",
            "Wireless modes the service can be started in:",
            "  WIRELESS (no takeover)          - leaves CarPlay alone",
            "  WIRELESS TAKEOVER - CarPlay paused",
            "",
            "应用现在的状态文案（简体中文，默认）：",
            "  未连接 / 连接中 / 已停止 / 等待手机 / 接收服务未运行",
        ]
    elif mode == "pairing":
        chip(d, (60, 200), "等待手机", ACCENT)
        lines = [
            "用手机的 HiCar 扫二维码，或直接输入 6 位连接码。",
            "",
            "配对码",
            "     1 2 3 4 5 6",
            "",
            "右边的二维码是 src/qr_display.js 算出的真实位图，",
            "（载荷是示例值）。",
        ]
    else:
        chip(d, (60, 200), "连接中", OK)
        lines = [
            "手机已连上，正在协商音视频并起画面。",
            "",
            "画质请求（默认保守）：",
            "  1280x720 @ 30   default",
            "  1920x720 @ 60   --video 1920 720 60   (not yet verified on car)",
        ]
    y = 290
    for line in lines:
        d.text((60, y), line, font=font(26), fill=DIM if line.startswith("  ") else FG)
        y += 42
    return img, d


def load_qr():
    with open(os.path.join(TMP, "qr.meta.json"), "r", encoding="utf-8") as fh:
        meta = json.load(fh)
    with open(os.path.join(TMP, "qr.rgba"), "rb") as fh:
        raw = fh.read()
    return Image.frombytes("RGBA", (meta["width"], meta["height"]), raw).convert("RGB"), meta


def main():
    if not os.path.exists(os.path.join(TMP, "qr.rgba")):
        print("先跑 node tools/app/render-qr-bitmap.js 生成二维码位图 ✗", file=sys.stderr)
        return 1
    os.makedirs(OUT, exist_ok=True)
    written = []

    for mode, name in (("idle", "screen-idle.png"), ("connecting", "screen-connecting.png")):
        img, _ = screen_status(mode)
        path = os.path.join(OUT, name)
        img.save(path)
        written.append(path)

    img, d = screen_status("pairing")
    qr, meta = load_qr()
    pad = 24
    plate = Image.new("RGB", (qr.width + 2 * pad, qr.height + 2 * pad), (255, 255, 255))
    plate.paste(qr, (pad, pad))
    img.paste(plate, (W - 700, 150))
    d.text((W - 700, 150 + plate.height + 18),
           "pairing QR (real bitmap, example payload)", font=font(22), fill=DIM)
    path = os.path.join(OUT, "screen-pairing.png")
    img.save(path)
    written.append(path)

    plate_big = Image.new("RGB", (qr.width + 80, qr.height + 80), (255, 255, 255))
    plate_big.paste(qr, (40, 40))
    path = os.path.join(OUT, "pairing-qr.png")
    plate_big.save(path)
    written.append(path)

    for path in written:
        print("已写出 " + os.path.relpath(path, ROOT) + "  (" + str(os.path.getsize(path)) + " B)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
