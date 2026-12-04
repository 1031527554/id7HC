#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""把 oracle 导出的向量 JSON 转成回放器用的 TSV（native/hicar7-recv/tests/test_vectors.cpp）。

支持两种常见形状（其它形状会被明确拒绝，不猜）：
  A) 对象数组： [{"suite":"crc16","case":"c0","input_hex":"3132","expected_hex":"bb3d","note":"..."}]
  B) 分组对象： {"suites":[{"suite":"crc16","cases":[{"case":"c0","input":"...","expected":"..."}]}]}

字段名兼容：input/input_hex/input_text，expected/expected_hex/expected_text，case/name/id。
TSV 列：suite<TAB>case<TAB>input<TAB>expected<TAB>note

用法： python tools/vectors/json_to_tsv.py <vectors.json> <out.tsv>
"""
import json
import sys


def pick(d: dict, names, default=""):
    for n in names:
        if n in d and d[n] is not None:
            return str(d[n])
    return default


def flatten(doc):
    rows = []
    if isinstance(doc, list):
        for item in doc:
            rows.append((pick(item, ["suite"], "unknown"), item))
    elif isinstance(doc, dict) and isinstance(doc.get("suites"), list):
        for group in doc["suites"]:
            suite = pick(group, ["suite", "name"], "unknown")
            for case in group.get("cases", []):
                rows.append((suite, case))
    else:
        raise SystemExit("unsupported JSON shape: expected an array or {'suites':[...]}")
    return rows


def main() -> int:
    if len(sys.argv) != 3:
        raise SystemExit(__doc__)
    with open(sys.argv[1], encoding="utf-8") as fh:
        doc = json.load(fh)
    rows = flatten(doc)
    out = ["# 由 tools/vectors/json_to_tsv.py 从 oracle JSON 生成；请勿手改",
           "# 格式：suite<TAB>case<TAB>input<TAB>expected<TAB>note", ""]
    for i, (suite, case) in enumerate(rows):
        out.append("\t".join([
            suite,
            pick(case, ["case", "name", "id"], f"row{i}"),
            pick(case, ["input", "input_hex", "input_text"]),
            pick(case, ["expected", "expected_hex", "expected_text"]),
            pick(case, ["note", "source", "comment"]),
        ]))
    with open(sys.argv[2], "w", encoding="utf-8", newline="\n") as fh:
        fh.write("\n".join(out) + "\n")
    print(f"wrote {sys.argv[2]}: {len(rows)} rows")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
