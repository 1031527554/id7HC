#!/usr/bin/env python3
"""从**开源中文字体**生成应用用的 16×16 点阵字模（只含我们真正用到的字）。

为什么要自己出字模：应用连渲染器的客户端**没有文字 API** ✓，所以状态提示是自带点阵画的
（`apps/hicar7_app/src/text_display.js`）。原来只有 A–Z/0–9 的 3×5 点阵 ✗ ⇒ **物理上画不出中文** ✗，
当初只能把界面文案全改成 ASCII ✗。这个脚本把中文补上 ✓。

2026-12-04 加的**第二类用字**（服务日志）：
    应用还有个"查看日志"浮层（`apps/hicar7_app/src/log_display.js`），日志是**车机服务端写的**
    （`native/hicar7-recv/src/**.cpp` 里的 `logf_out/logf_err/printf` 字面量），几乎全是中文 ✗。
    只给界面文案出字模（原来 34 个字）⇒ 日志里绝大多数汉字**没有字模**，`log_display.js` 的
    `glyphOf()` 会把它们一律画成 `?` ✗ —— 等于日志浮层白做 ✗。
    所以这里再抽一遍 **`native/hicar7-recv/src/**/*.{cpp,h}` 中字符串字面量里的非 ASCII 字符** ✓。
    **必须跳过注释**：那些文件里的中文注释有几万字，全出字模会让表膨胀几倍 ✗；
    所以用一个小的扫描器（跟踪引号 / 行注释 / 块注释 / 转义 `\\"`），只收**双引号字符串字面量**里的码位 ✓。

字体与许可（**重要，别换成商用字体** ✗）：
    文泉驿正黑 WenQuanYi Zen Hei — **GPL-2.0 或更新，附字体例外（Font Exception）**，
    字体例外明确允许把字形嵌入文档/程序 ✓。来源：Ubuntu `fonts-wqy-zenhei` 包
    （`usr/share/fonts/truetype/wqy/wqy-zenhei.ttc`）。
    我们**只提交生成出来的点阵表**与这份来源说明 ✓，**不提交字体文件本身** ✗。
    归属写进 THIRD_PARTY_NOTICES.md 与两个组件包的 NOTICE ✓。

产出：
    `apps/hicar7_app/src/cjk_font.js`      —— `{"字": [16 行 × 2 字节位图]}`（Node 8 可直接 require ✓）
    `apps/hicar7_app/src/cjk_chars.json`   —— 用字清单 `{"ui":[...], "logs":[...], "total":N}`（按码位排序 ✓）
    `apps/hicar7_app/src/strings.zh.js`    —— 应用 require 的 JS 版文案

跑法：
    python tools/app/gen-cjk-glyphs.py --font <wqy-zenhei.ttc>     # 出字模
    python tools/app/gen-cjk-glyphs.py --font <...> --check        # 只核对（CI/总验用；缺字/漂移则退出 1）

**任何一个用字画不出字模就报错退出非 0** ✓（绝不静默丢掉、绝不把 `.notdef` 方框当字模 ✗）。
"""
import argparse
import json
import os
import sys
import unicodedata

from PIL import Image, ImageDraw, ImageFont

# Windows 的控制台默认是 GBK，打印 ✓/✗ 会直接抛 UnicodeEncodeError ⇒ 本脚本的控制台输出**只用 ASCII** ✓
# （中文注释仍写在生成的文件里 ✓）。这一步是实测踩出来的 ✗。
if hasattr(sys.stdout, "reconfigure"):
    try:
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
        sys.stderr.reconfigure(encoding="utf-8", errors="replace")
    except Exception:
        pass

OK = "[ok]"
BAD = "[FAIL]"

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
PHRASES = os.path.join(ROOT, "apps", "hicar7_app", "src", "strings.zh.json")
NATIVE_SRC = os.path.join(ROOT, "native", "hicar7-recv", "src")
OUT_JS = os.path.join(ROOT, "apps", "hicar7_app", "src", "cjk_font.js")
OUT_STRINGS = os.path.join(ROOT, "apps", "hicar7_app", "src", "strings.zh.js")
OUT_CHARS = os.path.join(ROOT, "apps", "hicar7_app", "src", "cjk_chars.json")

CELL = 16          # 点阵边长（像素）
THRESHOLD = 96     # 灰度阈值：>= 阈值算亮点
LITERAL_EXTS = (".cpp", ".h")

# 私用区码位：任何字体都不该有它的字形 ⇒ 用它渲染出 **.notdef** 参考位图，
# 用来识别"字体根本没这个字"（否则会静默画成方框 ✗）。实测：本字体缺失的字全都渲染成同一个方框。
NOTDEF_REF = "\ue000"


# --------------------------------------------------------------------------- 抽取用字

def scan_string_literals(text):
    """扫一段 C/C++ 源码，只返回**双引号字符串字面量**里的非 ASCII 码位。

    规则（跳过非字面量代码与注释）：
      · `//` 行注释、`/* */` 块注释里的内容**一律不收** ✓（中文注释占绝大多数 ✗）；
      · `'...'` 字符字面量里的内容也不收（本需求只要"字符串字面量"）；
      · 字符串里的 `\\` 转义与续行（`\\` + 换行）跳过，`\\"` 不当结束引号 ✓。

    返回 `(chars, end_state)`。`end_state != "code"` 表示扫到文件尾还没闭合；
    返回值里同时给出"跨行"错误（字符串/字符字面量里出现裸换行 ⇒ 引号不平衡或用了 raw string，
    两者都会让扫描结果**不可信**，所以调用方要**报错退出**，不许静默继续 ✗）。
    """
    out = []
    problems = []
    i = 0
    n = len(text)
    state = "code"        # code | line | block | string | char
    while i < n:
        c = text[i]
        if state == "code":
            if c == "/" and i + 1 < n:
                if text[i + 1] == "/":
                    state = "line"
                    i += 2
                    continue
                if text[i + 1] == "*":
                    state = "block"
                    i += 2
                    continue
            if c == '"':
                state = "string"
                i += 1
                continue
            if c == "'":
                state = "char"
                i += 1
                continue
            i += 1
            continue
        if state == "line":
            if c == "\n":
                state = "code"
            i += 1
            continue
        if state == "block":
            if c == "*" and i + 1 < n and text[i + 1] == "/":
                state = "code"
                i += 2
                continue
            i += 1
            continue
        if state == "string":
            if c == "\\":
                i += 2
                continue
            if c == '"':
                state = "code"
                i += 1
                continue
            if c == "\n":
                problems.append("字符串字面量跨行/引号不平衡")
                state = "code"
                i += 1
                continue
            if ord(c) > 0x7F:
                out.append(c)
            i += 1
            continue
        # char literal
        if c == "\\":
            i += 2
            continue
        if c == "'":
            state = "code"
            i += 1
            continue
        if c == "\n":
            problems.append("字符字面量跨行/引号不平衡")
            state = "code"
            i += 1
            continue
        i += 1
        continue
    if state == "string":
        problems.append("文件末尾字符串字面量没有闭合")
    elif state == "block":
        problems.append("文件末尾块注释没有闭合")
    elif state == "char":
        problems.append("文件末尾字符字面量没有闭合")
    return out, problems


def list_native_sources():
    files = []
    for dirpath, dirnames, filenames in os.walk(NATIVE_SRC):
        dirnames.sort()
        for name in filenames:
            if name.endswith(LITERAL_EXTS):
                files.append(os.path.join(dirpath, name))
    files.sort()
    return files


def literal_chars():
    """返回 `(sorted_chars, scanned_files, problems)`。"""
    files = list_native_sources()
    chars = set()
    problems = []
    for path in files:
        try:
            with open(path, "r", encoding="utf-8") as fh:
                text = fh.read()
        except UnicodeDecodeError as exc:
            problems.append("%s 不是 UTF-8（%s）" % (path, exc))
            continue
        if text.startswith("\ufeff"):
            text = text[1:]
        got, found = scan_string_literals(text)
        for why in found:
            problems.append("%s：%s" % (os.path.relpath(path, ROOT), why))
        chars.update(got)
    return sorted(chars), len(files), problems


def ui_chars(phrases):
    chars = set()
    for key, value in phrases.items():
        if key.startswith("_"):
            continue
        for ch in str(value):
            if ord(ch) > 0x7F:            # 只给非 ASCII 出字模；ASCII 仍走原来的 3×5 ✓
                chars.add(ch)
    return sorted(chars)


def ui_keys(phrases):
    return [k for k in phrases.keys() if not k.startswith("_")]


# --------------------------------------------------------------------------- 出字模

def is_blank_by_design(ch):
    """按设计就没有点阵的码位（空白、格式控制）：不是"缺字"，但也**显式报出来** ✓。"""
    return ch.isspace() or unicodedata.category(ch) in ("Cf", "Cc", "Zs", "Zl", "Zp")


def render_glyph(font, ch):
    img = Image.new("L", (CELL, CELL), 0)
    draw = ImageDraw.Draw(img)
    try:
        box = draw.textbbox((0, 0), ch, font=font)
        w, h = int(box[2] - box[0]), int(box[3] - box[1])
        # 坐标**必须是整数**：Pillow 对小数坐标走"子像素定位"（ImageDraw.text 里
        # int(x) + math.modf 的小数部分交给 FreeType），实测 U+2014 `—` 之类字形会被**整个丢掉**
        # （画出来全 0 ⇒ 屏幕上就是漏字 ✗）。用 // 取整 ⇒ 小数部分恒为 0 ✓。
        ox = (CELL - w) // 2 - int(box[0])
        oy = (CELL - h) // 2 - int(box[1])
        draw.text((ox, oy), ch, font=font, fill=255)
    except Exception:
        draw.text((0, 0), ch, font=font, fill=255)
    rows = []
    for y in range(CELL):
        row = 0
        for x in range(CELL):
            if img.getpixel((x, y)) >= THRESHOLD:
                row |= 1 << (CELL - 1 - x)
        rows.append(row)
    return rows


def render_all(font, chars):
    """返回 `(glyphs, skipped_blank, failures)`。失败**不静默**：调用方退出非 0 ✓。"""
    notdef = render_glyph(font, NOTDEF_REF)
    glyphs = {}
    skipped = []
    failures = []
    for ch in chars:
        if is_blank_by_design(ch):
            skipped.append(ch)
            continue
        rows = render_glyph(font, ch)
        if all(v == 0 for v in rows):
            failures.append((ch, "在 %d×%d 网格里画不出任何像素" % (CELL, CELL)))
            continue
        if rows == notdef:
            failures.append((ch, "字体里没有这个字形（渲染成了 .notdef 方框）"))
            continue
        glyphs[ch] = rows
    return glyphs, skipped, failures


# --------------------------------------------------------------------------- 清单

def make_manifest(ui, logs):
    total = len(set(ui) | set(logs))
    return {"ui": list(ui), "logs": list(logs), "total": total}


def read_manifest():
    with open(OUT_CHARS, "r", encoding="utf-8") as fh:
        return json.load(fh)


def write_manifest(manifest):
    with open(OUT_CHARS, "w", encoding="utf-8", newline="\n") as fh:
        fh.write(json.dumps(manifest, ensure_ascii=False, indent=2))
        fh.write("\n")


# --------------------------------------------------------------------------- 主流程

def load_phrases():
    with open(PHRASES, "r", encoding="utf-8") as fh:
        return json.load(fh)


def do_check(phrases):
    """只核对：清单与源码一致 + 字模覆盖并集。不需要字体、不写文件 ✓。"""
    ui = ui_chars(phrases)
    logs, scanned, problems = literal_chars()
    if problems:
        print("扫描服务日志字面量时有问题：" + BAD, file=sys.stderr)
        for why in problems:
            print("  - " + why, file=sys.stderr)
        return 1
    if scanned == 0 or not logs:
        print("服务日志字面量一个字都没扫到（目录或规则错了）" + BAD, file=sys.stderr)
        return 1

    if not os.path.exists(OUT_CHARS):
        print("用字清单不存在：src/cjk_chars.json（跑不带 --check 的命令生成）" + BAD, file=sys.stderr)
        return 1
    manifest = read_manifest()
    want = make_manifest(ui, logs)
    if manifest != want:
        print("用字清单与源码不一致（改过文案或服务端日志就要重跑生成器）" + BAD, file=sys.stderr)
        for key in ("ui", "logs", "total"):
            got = manifest.get(key)
            exp = want[key]
            if got != exp:
                if isinstance(exp, list):
                    missing = [c for c in exp if c not in (got or [])]
                    extra = [c for c in (got or []) if c not in exp]
                    print("  %s：缺 %s / 多 %s" % (key, "".join(missing), "".join(extra)), file=sys.stderr)
                else:
                    print("  %s：清单 %s / 实际 %s" % (key, got, exp), file=sys.stderr)
        return 1

    if not os.path.exists(OUT_JS):
        print("字模文件不存在：src/cjk_font.js（跑不带 --check 的命令生成）" + BAD, file=sys.stderr)
        return 1
    text = open(OUT_JS, "r", encoding="utf-8").read()
    # 空白/格式码位按设计没有点阵，核字模时也按同样规则排除（规则在两边保持一致 ✓）
    required = [ch for ch in sorted(set(ui) | set(logs)) if not is_blank_by_design(ch)]
    missing = [ch for ch in required if ('"' + ch + '"') not in text]
    if missing:
        print("字模缺字：%s（改过 strings.zh.json 或服务端日志就要重跑生成器）%s"
              % ("".join(missing), BAD), file=sys.stderr)
        return 1

    print("cjk_font: %d 个用字全部有字模（界面 %d + 服务日志字面量 %d），短语 %d 条 %s"
          % (len(required), len(ui), len(logs), len(ui_keys(phrases)), OK))
    return 0


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--font", required=True, help="开源中文字体路径（wqy-zenhei.ttc）")
    parser.add_argument("--check", action="store_true", help="只核对已生成的字模与清单是否覆盖全部用字")
    args = parser.parse_args()

    phrases = load_phrases()
    if args.check:
        return do_check(phrases)

    if not os.path.exists(args.font):
        print("字体不存在：" + args.font, file=sys.stderr)
        return 1

    ui = ui_chars(phrases)
    logs, scanned, problems = literal_chars()
    if problems:
        print("扫描服务日志字面量时有问题（扫描结果不可信，拒绝出字模）" + BAD, file=sys.stderr)
        for why in problems:
            print("  - " + why, file=sys.stderr)
        return 1
    if scanned == 0 or not logs:
        print("服务日志字面量一个字都没扫到（目录或规则错了）" + BAD, file=sys.stderr)
        return 1

    required = sorted(set(ui) | set(logs))
    font = ImageFont.truetype(args.font, CELL)
    glyphs, skipped, failures = render_all(font, required)
    if failures:
        print("有 %d 个字画不出字模，**拒绝生成**（绝不静默丢掉 ✗）：%s" % (len(failures), BAD),
              file=sys.stderr)
        for ch, why in failures:
            print("  U+%04X %s：%s" % (ord(ch), ch, why), file=sys.stderr)
        return 1
    if skipped:
        print("注意：%d 个空白/格式码位按设计无点阵（显式列出，不算失败）：%s"
              % (len(skipped), " ".join("U+%04X" % ord(c) for c in skipped)))
        required = [ch for ch in required if ch in glyphs]

    lines = []
    lines.append("// 本文件由 tools/app/gen-cjk-glyphs.py **生成**，不要手改 ✓。")
    lines.append("//")
    lines.append("// 字形来源：文泉驿正黑 WenQuanYi Zen Hei（GPL-2.0 或更新，附字体例外 ⇒ 允许嵌入字形 ✓）。")
    lines.append("// 只含两类用字（%d 个字，%d×%d 点阵）✓：" % (len(required), CELL, CELL))
    lines.append("//   · 界面文案 apps/hicar7_app/src/strings.zh.json 的用字（%d 个）" % len(ui))
    lines.append("//   · 服务日志 native/hicar7-recv/src/**/*.{cpp,h} 里**字符串字面量**的非 ASCII 字符（%d 个）" % len(logs))
    lines.append("//     —— **不含注释**里的字 ✗（那会让表膨胀几倍）；用字清单见 src/cjk_chars.json ✓。")
    lines.append("// 归属见 THIRD_PARTY_NOTICES.md 与组件包内 NOTICE ✓。")
    lines.append("'use strict';")
    lines.append("")
    lines.append("var CELL = %d;" % CELL)
    lines.append("")
    lines.append("/* 每个字 16 行；每行 16 位，最高位是最左边的像素。 */")
    lines.append("var GLYPHS = {")
    for index, ch in enumerate(required):
        rows = ", ".join(str(v) for v in glyphs[ch])
        comma = "," if index + 1 < len(required) else ""
        lines.append('  "%s": [%s]%s' % (ch, rows, comma))
    lines.append("};")
    lines.append("")
    lines.append("module.exports = { cell: CELL, glyphs: GLYPHS };")
    lines.append("")

    with open(OUT_JS, "w", encoding="utf-8", newline="\n") as fh:
        fh.write("\n".join(lines))

    write_manifest(make_manifest(ui, logs))

    # 同时生成一份 **JS 模块**版文案（车机的 OAP linker 只链 mgu-app.json 里列出的模块 ✓，
    # JSON 用 require 能不能链上没有把握 ✗ ⇒ 应用只 require JS ✓，JSON 仍是人改的**单一来源** ✓，
    # 两者是否一致由用例 app_cjk_font.test.js 钉住 ✓。
    js_lines = []
    js_lines.append("// 本文件由 tools/app/gen-cjk-glyphs.py 从 src/strings.zh.json **生成**，不要手改 ✓。")
    js_lines.append("'use strict';")
    js_lines.append("")
    js_lines.append("module.exports = {")
    keys = ui_keys(phrases)
    for index, key in enumerate(keys):
        comma = "," if index + 1 < len(keys) else ""
        js_lines.append('  %s: "%s"%s' % (key, phrases[key], comma))
    js_lines.append("};")
    js_lines.append("")
    with open(OUT_STRINGS, "w", encoding="utf-8", newline="\n") as fh:
        fh.write("\n".join(js_lines))

    print("已生成 src/strings.zh.js：%d 条文案（单一来源仍是 strings.zh.json）" % len(keys))
    print("已生成 src/cjk_chars.json：界面 %d + 日志 %d，并集 %d（按码位排序）"
          % (len(ui), len(logs), len(required)))
    print("已生成 src/cjk_font.js：%d 个字（%d×%d），%d 字节（扫了 %d 个服务端源文件）"
          % (len(required), CELL, CELL, os.path.getsize(OUT_JS), scanned))
    return 0


if __name__ == "__main__":
    sys.exit(main())
