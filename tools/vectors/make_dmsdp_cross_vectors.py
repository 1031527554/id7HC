#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""把上游的 dmsdp 交叉向量（Kotlin 的 CrossVectors.kt）转成 C++ 常量头。

上游文件：hicar-id7/src/OpenHC/core/dmsdp/src/test/kotlin/.../CrossVectors.kt
产物：native/hicar7-recv/tests/dmsdp_cross_vectors.h（**测试专用**，不随服务发布）

为什么生成而不是手抄：这些向量是几百个十六进制字符的长串，手抄必然出错；生成还带来
可重跑与出处可追溯。名字保持上游原名，只在前面加 k 前缀（C++ 常量命名习惯）。

用法：python tools/vectors/make_dmsdp_cross_vectors.py [上游 CrossVectors.kt 路径]
"""
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
DEFAULT_SRC = os.path.join(
    ROOT, "src", "OpenHC", "core", "dmsdp", "src", "test", "kotlin",
    "io", "github", "gcbond", "openhc", "core", "dmsdp", "CrossVectors.kt")
DEFAULT_OUT = os.path.join(ROOT, "native", "hicar7-recv", "tests", "dmsdp_cross_vectors.h")


def parse_constants(text: str):
    """返回 [(name, hex)]；只认 `const val NAME = "..." [+ "..."]*` 形式。"""
    out = []
    pattern = re.compile(r'const\s+val\s+([A-Za-z0-9_]+)\s*=\s*((?:\s*"[0-9A-Fa-f]*"\s*\+?)+)', re.S)
    for match in pattern.finditer(text):
        name = match.group(1)
        value = "".join(re.findall(r'"([0-9A-Fa-f]*)"', match.group(2)))
        if not value:
            continue
        if len(value) % 2 != 0 or not re.fullmatch(r"[0-9A-Fa-f]+", value):
            raise SystemExit(f"{name}: 不是合法的偶数长度十六进制串")
        out.append((name, value))
    return out


def cpp_name(upstream_name: str) -> str:
    """SESSION_NEG_REQUEST → kSessionNegRequest（C++ 常量命名习惯）。"""
    parts = [p for p in upstream_name.split("_") if p]
    if not parts:
        raise SystemExit(f"无法转换的名字: {upstream_name}")
    return "k" + parts[0][0].upper() + parts[0][1:].lower() + "".join(
        p[0].upper() + p[1:].lower() for p in parts[1:])


def main() -> int:
    src = sys.argv[1] if len(sys.argv) > 1 else DEFAULT_SRC
    out = sys.argv[2] if len(sys.argv) > 2 else DEFAULT_OUT
    if not os.path.isfile(src):
        raise SystemExit(f"找不到上游 CrossVectors.kt: {src}")
    constants = parse_constants(open(src, encoding="utf-8").read())
    if not constants:
        raise SystemExit("没有解析出任何常量（上游格式变了？）")

    lines = [
        "// SPDX-License-Identifier: GPL-3.0-only",
        "// **自动生成，请勿手改** —— 由 tools/vectors/make_dmsdp_cross_vectors.py 从上游",
        "// OpenHC (GPL-3.0-only) core/dmsdp 的测试文件 CrossVectors.kt 生成。",
        "// 这些向量由另一份独立实现用合成值（会话密钥 00..0f、随机序列 (i*37+11)&0xFF）生成，",
        "// 用于逐字节对照我们的实现。仅在测试里使用，不随服务二进制发布。",
        "//",
        f"// 源文件：{os.path.relpath(src, ROOT).replace(os.sep, '/')}",
        f"// 常量个数：{len(constants)}",
        "#pragma once",
        "",
        "namespace dmsdp_cross {",
        "",
    ]
    for name, value in constants:
        cpp = cpp_name(name)
        # 长串按 96 个字符切成多行，避免超长行
        chunks = [value[i:i + 96] for i in range(0, len(value), 96)]
        if len(chunks) == 1:
            lines.append(f'// 上游常量名：{name}')
            lines.append(f'constexpr const char* {cpp} = "{chunks[0]}";')
        else:
            lines.append(f'// 上游常量名：{name}')
            lines.append(f'constexpr const char* {cpp} =')
            for i, chunk in enumerate(chunks):
                suffix = ";" if i == len(chunks) - 1 else ""
                lines.append(f'    "{chunk}"{suffix}')
        lines.append(f"// 字节数 {len(value) // 2}")
        lines.append("")
    lines.append("} // namespace dmsdp_cross")
    lines.append("")

    with open(out, "w", encoding="utf-8", newline="\n") as fh:
        fh.write("\n".join(lines))
    print(f"wrote {out}: {len(constants)} constants, {sum(len(v) // 2 for _, v in constants)} bytes total")
    for name, value in constants:
        print(f"  {name}: {len(value) // 2} 字节")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
