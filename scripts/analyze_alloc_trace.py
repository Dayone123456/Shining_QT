#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""analyze_alloc_trace.py —— 把 memtrack 的分配记录汇总成"谁分配的"报表

用法:
    python scripts/analyze_alloc_trace.py <memtrack.json> [--vad <memvad.json>] [--top 25] [--md out.md]

输出:
    * 按调用点聚合的分配总量 / 存活量 / 次数
    * 疑似泄漏 (分配后从未释放) 的调用点
    * 如果给了 --vad, 还能算出"跟踪到的分配占进程提交量的比例", 用来判断覆盖率
"""

import argparse
import json
import os
import sys
from collections import OrderedDict

# Windows 控制台默认是 GBK/cp936, 直接 print 中文再被管道读取会变成乱码。
# 强制 stdout/stderr 用 UTF-8 输出。
try:
    sys.stdout.reconfigure(encoding="utf-8")
    sys.stderr.reconfigure(encoding="utf-8")
except Exception:
    pass

SYSTEM_HINTS = (
    "ntdll", "kernel32", "kernelbase", "ucrtbase", "vcruntime", "msvcrt",
    "api-ms-win", "rpcrt4", "user32", "gdi32", "memtrack", "recordAllocation",
    "captureFrames", "hookRtl", "hookVirtual",
)


def is_system(module, symbol):
    low = (module or "").lower()
    sym = (symbol or "").lower()
    for hint in SYSTEM_HINTS:
        if low.startswith(hint) or hint in sym:
            return True
    return False


def frame_label(frame):
    module = frame.get("module", "?")
    symbol = frame.get("symbol", "?")
    if module in ("?", "") and symbol.startswith("0x"):
        return symbol
    return "%s!%s" % (module, symbol)


def pick_site(stack):
    """挑一个"最有信息量"的调用点: 第一个既不是系统库也不是跟踪器自身的帧"""
    for frame in stack:
        module = frame.get("module", "")
        symbol = frame.get("symbol", "")
        if is_system(module, symbol):
            continue
        return frame_label(frame), frame
    if stack:
        return frame_label(stack[-1]), stack[-1]
    return "<无栈>", {}


def main():
    ap = argparse.ArgumentParser(description="汇总 memtrack 分配记录")
    ap.add_argument("trace", help="memtrack 生成的 JSON")
    ap.add_argument("--vad", help="memvad 快照 JSON, 用于计算覆盖率")
    ap.add_argument("--top", type=int, default=25, help="显示前 N 个调用点")
    ap.add_argument("--md", help="输出 Markdown 文件")
    ap.add_argument("--json", help="输出汇总 JSON 文件")
    args = ap.parse_args()

    if not os.path.exists(args.trace):
        print("找不到 %s" % args.trace, file=sys.stderr)
        return 2

    with open(args.trace, "r", encoding="utf-8") as fp:
        data = json.load(fp)

    allocations = data.get("allocations", [])
    totals = data.get("totals", {})

    sites = OrderedDict()
    for rec in allocations:
        stack = rec.get("stack", [])
        key, frame = pick_site(stack)
        entry = sites.setdefault(key, {
            "bytes": 0, "live": 0, "count": 0, "max": 0,
            "kind": rec.get("kind", "?"), "stack": [],
        })
        size = rec.get("size", 0)
        entry["bytes"] += size
        entry["count"] += 1
        entry["max"] = max(entry["max"], size)
        if not rec.get("freed", False):
            entry["live"] += size
        if not entry["stack"]:
            entry["stack"] = [frame_label(f) for f in stack][:8]

    ordered = sorted(sites.items(), key=lambda kv: kv[1]["bytes"], reverse=True)

    # 覆盖率: 跟踪到的分配量 / 进程提交量
    coverage = None
    if args.vad and os.path.exists(args.vad):
        with open(args.vad, "r", encoding="utf-8") as fp:
            vad = json.load(fp)
        commit = vad.get("totals", {}).get("privateUsage", 0)
        if commit:
            coverage = totals.get("allocBytes", 0) / float(commit)

    def human(n):
        n = float(n)
        for unit in ("B", "KB", "MB", "GB"):
            if n < 1024 or unit == "GB":
                return "%.2f %s" % (n, unit)
            n /= 1024

    lines = []
    lines.append("==== memtrack 分配归因汇总 ====")
    lines.append("记录条数: %d   总分配: %s   仍存活: %s   丢弃: %d"
                 % (totals.get("records", len(allocations)),
                    human(totals.get("allocBytes", 0)),
                    human(totals.get("liveBytes", 0)),
                    totals.get("dropped", 0)))
    lines.append("记录阈值: >= %s" % human(data.get("minBytes", 0)))
    if coverage is not None:
        lines.append("覆盖率: 跟踪到的分配量 = 进程提交量的 %.1f%%" % (coverage * 100))
    lines.append("")
    lines.append("---- 按调用点汇总 (按分配总量) ----")
    lines.append("%-46s %12s %12s %8s %12s" % ("调用点", "分配总量", "仍存活", "次数", "单次最大"))
    for key, entry in ordered[:args.top]:
        lines.append("%-46s %12s %12s %8d %12s"
                     % (key[:46], human(entry["bytes"]), human(entry["live"]),
                        entry["count"], human(entry["max"])))
    lines.append("")
    lines.append("---- 疑似泄漏 (分配后从未释放) ----")
    leaks = [(k, v) for k, v in ordered if v["live"] > 0]
    if leaks:
        for key, entry in leaks[:args.top]:
            lines.append("%-46s 存活 %12s  次数 %d" % (key[:46], human(entry["live"]), entry["count"]))
            for frame in entry["stack"][:6]:
                lines.append("        %s" % frame)
    else:
        lines.append("(没有未释放的大块分配)")

    text = "\n".join(lines) + "\n"
    print(text)

    if args.md:
        with open(args.md, "w", encoding="utf-8") as fp:
            fp.write(text)
        print("已写出: %s" % args.md)

    if args.json:
        summary = {
            "totals": totals,
            "coverage": coverage,
            "sites": [
                {"site": k, "bytes": v["bytes"], "liveBytes": v["live"],
                 "count": v["count"], "maxBytes": v["max"], "stack": v["stack"]}
                for k, v in ordered
            ],
        }
        with open(args.json, "w", encoding="utf-8") as fp:
            json.dump(summary, fp, ensure_ascii=False, indent=2)
        print("已写出: %s" % args.json)

    return 0


if __name__ == "__main__":
    sys.exit(main())
