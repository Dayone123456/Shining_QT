# -*- coding: utf-8 -*-
"""umdh_stack_diff.py —— UMDH 堆快照文本报告的"按调用栈聚合 + 两次快照 diff"

UMDH 的 .ump 是二进制, 必须先转成文本:
    umdh.exe -f snapshot.ump -o snapshot.txt
本脚本解析 UMDH 文本报告, 把分配按"分配点调用栈"聚合, 并比较两次快照的差异。

解析策略 (容错, 因为 UMDH 文本格式随 Windows 版本有差异):
  第一遍: 识别"栈块" —— 一行里同时出现 stack 与地址, 其后连续的
          "0x地址 模块!符号" 行都是栈帧; 记录 分配地址 -> 栈签名 的映射。
  第二遍: 识别"分配行" —— 按表头列位 (Address/Size) 或内联 Size= 解析出
          地址与大小, 再按地址回溯到栈签名。

  匹配不上地址的分配行不会被丢掉, 会汇总进 "<未能匹配调用栈>",
  这样"总量"始终是对的, 不会因为格式变动给出错误的结论。

用法:
    python scripts/tools/umdh_stack_diff.py A.txt B.txt --md out.md
    python scripts/tools/umdh_stack_diff.py A.txt --md out.md
    python scripts/tools/umdh_stack_diff.py A.txt B.txt --top 40 --json out.json
"""

import argparse
import json
import re
import sys
from collections import OrderedDict

BT = chr(96)   # markdown 行内代码的反引号

ADDR_RE = re.compile(r"(0x[0-9a-fA-F]{8,16})")
FRAME_RE = re.compile(r"^(0x[0-9a-fA-F]{8,16})\s+(.+)$")
SIZE_INLINE_RE = re.compile(r"[Ss]ize\s*[:=]\s*(0x[0-9a-fA-F]+|\d+)")
COL_SPLIT_RE = re.compile(r"\s{2,}")
UNMATCHED = "<未能匹配调用栈>"


def parse_int(text):
    text = text.strip()
    try:
        if text.lower().startswith("0x"):
            return int(text, 16)
        return int(text)
    except ValueError:
        return None


def human(n):
    if n >= 1 << 30:
        return "%.2f GB" % (n / float(1 << 30))
    if n >= 1 << 20:
        return "%.2f MB" % (n / float(1 << 20))
    if n >= 1 << 10:
        return "%.2f KB" % (n / float(1 << 10))
    return "%d B" % n


def is_stack_header(stripped):
    low = stripped.lower()
    if "stack" not in low:
        return False
    # 排除 "Stack trace for allocation at 0x..." 之外的干扰行
    return bool(ADDR_RE.search(stripped))


def frame_of(stripped):
    """识别栈帧行, 返回 (地址, 符号) 或 None"""
    m = FRAME_RE.match(stripped)
    if not m:
        return None
    rest = m.group(2).strip()
    if not rest:
        return None
    if "!" in rest[:100] or rest.startswith("("):
        return (m.group(1), rest.split("(")[0].strip())
    return None


def parse_header_columns(lines):
    """找形如 'Type:  Process ID:  ...  Address:  ...  Size:  ...' 的表头行"""
    for raw in lines:
        cols = [c.strip() for c in COL_SPLIT_RE.split(raw.strip()) if c.strip()]
        if len(cols) >= 2:
            names = [c.rstrip(":").strip().lower() for c in cols]
            if "size" in names and any(n.startswith("address") or n == "addr" for n in names):
                addr_idx = next(i for i, n in enumerate(names)
                                if n.startswith("address") or n == "addr")
                size_idx = names.index("size")
                return addr_idx, size_idx
    return None


def parse_umdh(path):
    with open(path, "r", encoding="utf-8-sig", errors="replace") as fh:
        raw_lines = fh.read().splitlines()

    lines = [l.strip() for l in raw_lines]
    cols = parse_header_columns(lines)

    # ---------- 第一遍: 栈块 ----------
    stacks = OrderedDict()
    stack_by_addr = {}
    ordered_keys = []
    addrless_keys = []

    i = 0
    n = len(lines)
    while i < n:
        line = lines[i]
        if is_stack_header(line):
            maddr = ADDR_RE.search(line)
            frames = []
            j = i + 1
            while j < n:
                f = frame_of(lines[j])
                if f is None:
                    break
                frames.append(f)
                j += 1
            key = " <- ".join(x[1] for x in frames) if frames else "(空栈)"
            if key not in stacks:
                stacks[key] = {"bytes": 0, "count": 0, "frames": [x[1] for x in frames]}
                ordered_keys.append(key)
            if maddr:
                stack_by_addr[maddr.group(1).lower()] = key
            else:
                addrless_keys.append(key)
            i = j
            continue
        i += 1

    # ---------- 第二遍: 分配行 ----------
    unmatched = {"bytes": 0, "count": 0}
    addrless_cursor = 0
    for line in lines:
        if not line or is_stack_header(line):
            continue
        if frame_of(line):
            continue

        addr = None
        size = None
        if cols:
            parts = [p for p in COL_SPLIT_RE.split(line) if p.strip()]
            if len(parts) > max(cols):
                a = parse_int(parts[cols[0]])
                s = parse_int(parts[cols[1]])
                if a is not None and s is not None:
                    addr, size = a, s
        if size is None:
            m = SIZE_INLINE_RE.search(line)
            if m:
                size = parse_int(m.group(1))
                ma = ADDR_RE.search(line)
                if ma:
                    addr = parse_int(ma.group(1))
        if size is None or size <= 0:
            continue

        key = None
        if addr is not None:
            key = stack_by_addr.get(hex(addr).lower())
            if key is None:
                key = stack_by_addr.get(("0x%016x" % addr).lower())
        if key is None and addrless_keys:
            # 栈块表头里没有地址时, 按出现顺序配对
            if addrless_cursor < len(addrless_keys):
                key = addrless_keys[addrless_cursor]
                addrless_cursor += 1
        if key is None:
            unmatched["bytes"] += size
            unmatched["count"] += 1
        else:
            stacks[key]["bytes"] += size
            stacks[key]["count"] += 1

    if unmatched["bytes"] > 0:
        stacks[UNMATCHED] = unmatched

    total = sum(v["bytes"] for v in stacks.values())
    recognized = sum(v["bytes"] for k, v in stacks.items() if k != UNMATCHED)
    return stacks, total, recognized, cols


def render(stacks, top, title, use_delta=False):
    lines = ["", "### " + title, "",
             "| 分配点调用栈 | " + ("增长量" if use_delta else "分配总量") + " | 次数 |",
             "|---|---:|---:|"]
    items = sorted(stacks.items(),
                   key=lambda kv: kv[1].get("delta", kv[1]["bytes"]),
                   reverse=True)[:top]
    for key, v in items:
        amount = v.get("delta", v["bytes"])
        count = v.get("delta_count", v["count"])
        lines.append("| " + BT + key.replace("|", "\\|") + BT +
                     " | " + human(amount) + " | " + str(count) + " |")
    if not items:
        lines.append("| (无记录) | 0 B | 0 |")
    lines.append("")
    return "\n".join(lines)


def main():
    ap = argparse.ArgumentParser(description="UMDH 快照按调用栈聚合与 diff")
    ap.add_argument("a", help="第一份 UMDH 文本报告")
    ap.add_argument("b", nargs="?", default="", help="第二份 UMDH 文本报告 (做 diff 时给)")
    ap.add_argument("--top", type=int, default=30, help="表格里显示多少条 (默认 30)")
    ap.add_argument("--md", default="", help="输出 markdown 文件")
    ap.add_argument("--json", default="", help="输出 json 文件")
    ap.add_argument("--quiet", action="store_true", help="不打印到控制台")
    args = ap.parse_args()

    a, total_a, rec_a, cols_a = parse_umdh(args.a)
    out = ["# UMDH 堆快照分析", "",
           "- A: " + BT + args.a + BT]
    if args.b:
        out.append("- B: " + BT + args.b + BT)
    out += ["",
            "A: 解析出 %d 个分配点, 分配总量 %s, 其中 %s 能匹配到调用栈" % (
                len(a), human(total_a), human(rec_a)),
            "",
            "> 表头列位: " + (str(cols_a) if cols_a else "未识别 (改用内联 Size= 解析)") +
            ("" if cols_a else " —— 如果总量明显不对, 说明这个版本的 UMDH 文本格式与预期不同, 请看原始文件核对"),
            ""]
    out.append(render(a, args.top, "A 快照: 按分配量排序"))

    diff_data = None
    b = None
    if args.b:
        b, total_b, rec_b, _ = parse_umdh(args.b)
        out.append("- B: 解析出 %d 个分配点, 分配总量 %s, 其中 %s 能匹配到调用栈" % (
            len(b), human(total_b), human(rec_b)))
        out += ["", "**净增 " + human(total_b - total_a) + "**", ""]

        grew = OrderedDict()
        for key, v in b.items():
            old = a.get(key, {"bytes": 0, "count": 0})
            delta = v["bytes"] - old["bytes"]
            if delta > 0:
                grew[key] = {"bytes": v["bytes"], "count": v["count"],
                             "delta": delta, "delta_count": v["count"] - old["count"]}
        out.append(render(grew, args.top, "两次快照之间增长的分配点", use_delta=True))

        shrunk = OrderedDict()
        for key, v in a.items():
            new = b.get(key, {"bytes": 0, "count": 0})
            delta = new["bytes"] - v["bytes"]
            if delta < 0:
                shrunk[key] = {"bytes": v["bytes"], "count": v["count"],
                               "delta": delta, "delta_count": v["count"] - new["count"]}
        if shrunk:
            out.append(render(shrunk, args.top, "两次快照之间减少的分配点", use_delta=True))

        diff_data = {"a_total": total_a, "b_total": total_b,
                     "grew": grew, "shrunk": shrunk}

    text = "\n".join(out)
    if args.md:
        with open(args.md, "w", encoding="utf-8") as fh:
            fh.write(text)
        print("[写出] " + args.md)
    if args.json:
        payload = {"a": dict(a), "b": dict(b) if b else None, "diff": diff_data}
        with open(args.json, "w", encoding="utf-8") as fh:
            json.dump(payload, fh, ensure_ascii=False, indent=2)
        print("[写出] " + args.json)
    if not args.quiet:
        print(text)


if __name__ == "__main__":
    sys.exit(main())
