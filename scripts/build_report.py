#!/usr/bin/env python
# -*- coding: utf-8 -*-
"""把 results/*.json 汇总成 docs/qml-memory-report.md。

每一份 JSON 对应一次测试运行 (一种 平台/RHI/渲染循环/页面模型 组合)。
"""
import argparse
import glob
import json
import os
from datetime import datetime

BT = chr(96)


def mb(value):
    return value / (1024.0 * 1024.0)


def fmt_mb(value):
    v = mb(value)
    sign = "+" if v >= 0 else ""
    return "%s%.2f MB" % (sign, v)


def fmt_delta_mb(value):
    return fmt_mb(value)


def first_supported(run):
    for s in run.get("strategies", []):
        if s.get("supported"):
            return s
    return None


def load_runs(results_dir):
    runs = []
    for path in sorted(glob.glob(os.path.join(results_dir, "*.json"))):
        with open(path, "r", encoding="utf-8") as fp:
            data = json.load(fp)
        data.setdefault("meta", {})["_file"] = os.path.basename(path)
        runs.append(data)
    return runs


def run_title(run):
    meta = run.get("meta", {})
    return "%s | %s | %s | %s" % (
        meta.get("pageKindName", "?"),
        meta.get("platform", "?"),
        meta.get("rhiBackend", "?"),
        meta.get("renderLoop", "?"),
    )


def section_create_cost(runs):
    out = []
    out.append("## 1. 创建一个 QML 页面需要多少内存")
    out.append("")
    out.append("下表是每种运行配置下, QQuickView 独立页面从创建到首帧渲染完成的增量。")
    out.append("")
    out.append("| 运行配置 | 虚拟内存 | 提交量 | 工作集 | 其中: QML 对象树 | 其中: 场景图/渲染 |")
    out.append("| --- | --- | --- | --- | --- | --- |")
    for run in runs:
        meta = run.get("meta", {})
        if meta.get("pageKind") != "view":
            continue
        s = first_supported(run)
        if not s:
            continue
        d = s["deltas"]
        out.append("| %s | %s | %s | %s | %s | %s |" % (
            run_title(run),
            fmt_delta_mb(d["createCost"]["virtualTotal"]),
            fmt_delta_mb(d["createCost"]["privateUsage"]),
            fmt_delta_mb(d["createCost"]["workingSet"]),
            fmt_delta_mb(d["qmlCost"]["workingSet"]),
            fmt_delta_mb(d["sgCost"]["workingSet"]),
        ))
    out.append("")
    return out


def section_release(runs):
    out = []
    out.append("## 2. 页面释放后, 内存到底回来没有")
    out.append("")
    out.append("每种释放手段在 QQuickView 页面上的实测结果。")
    out.append("归还 为正表示内存真的还给了系统, 残留 表示释放完仍然占着。")
    out.append("")
    for run in runs:
        meta = run.get("meta", {})
        if meta.get("pageKind") != "view":
            continue
        out.append("### %s" % run_title(run))
        out.append("")
        out.append("| 释放手段 | 归还虚拟内存 | 归还提交量 | 归还工作集 | 残留虚拟内存 | 残留提交量 | 残留工作集 |")
        out.append("| --- | --- | --- | --- | --- | --- | --- |")
        for s in run.get("strategies", []):
            if not s.get("supported"):
                out.append("| %s | 不支持 | - | - | - | - | - |" % s.get("name"))
                continue
            d = s["deltas"]
            out.append("| %s | %s | %s | %s | %s | %s | %s |" % (
                s.get("name"),
                fmt_delta_mb(d["returned"]["virtualTotal"]),
                fmt_delta_mb(d["returned"]["privateUsage"]),
                fmt_delta_mb(d["returned"]["workingSet"]),
                fmt_delta_mb(d["residual"]["virtualTotal"]),
                fmt_delta_mb(d["residual"]["privateUsage"]),
                fmt_delta_mb(d["residual"]["workingSet"]),
            ))
        out.append("")
    return out


def section_cycles(runs):
    out = []
    out.append("## 3. 反复创建/销毁是否累积泄漏")
    out.append("")
    out.append("同一进程内连续创建并释放页面, 观察每轮结束后的残留量。")
    out.append("残留基本不随轮次增长 = 没有泄漏。")
    out.append("")
    for run in runs:
        meta = run.get("meta", {})
        if meta.get("pageKind") != "view":
            continue
        cycles = run.get("cycles", [])
        if not cycles:
            continue
        by_strategy = {}
        for c in cycles:
            by_strategy.setdefault(c["strategy"], []).append(c)
        out.append("### %s" % run_title(run))
        out.append("")
        out.append("| 释放手段 | 轮次 | 创建成本(工作集) | 释放后残留(工作集) | 残留(提交量) |")
        out.append("| --- | --- | --- | --- | --- |")
        for strategy, items in by_strategy.items():
            for c in items:
                out.append("| %s | %d | %s | %s | %s |" % (
                    strategy,
                    c["index"],
                    fmt_delta_mb(c["createCost"]["workingSet"]),
                    fmt_delta_mb(c["residual"]["workingSet"]),
                    fmt_delta_mb(c["residual"]["privateUsage"]),
                ))
        out.append("")
    return out


def section_process(runs):
    out = []
    out.append("## 4. 整轮测试后的进程级变化")
    out.append("")
    out.append("| 运行配置 | 虚拟内存变化 | 提交量变化 | 工作集变化 | 线程变化 |")
    out.append("| --- | --- | --- | --- | --- |")
    for run in runs:
        start = run.get("processStart", {})
        end = run.get("processEnd", {})
        out.append("| %s | %s | %s | %s | %d |" % (
            run_title(run),
            fmt_delta_mb(end.get("virtualTotal", 0) - start.get("virtualTotal", 0)),
            fmt_delta_mb(end.get("privateUsage", 0) - start.get("privateUsage", 0)),
            fmt_delta_mb(end.get("workingSetTrimmed", 0) - start.get("workingSetTrimmed", 0)),
            end.get("threadCount", 0) - start.get("threadCount", 0),
        ))
    out.append("")
    return out


def build(results_dir):
    runs = load_runs(results_dir)
    if not runs:
        return "# QML 页面内存占用测试报告

没有找到结果文件, 请先运行 scripts/run_matrix.ps1。
"

    out = []
    out.append("# QML 页面内存占用测试报告")
    out.append("")
    out.append("> 生成时间: %s" % datetime.now().strftime("%Y-%m-%d %H:%M:%S"))
    out.append("> 数据来源: %s 下的 %d 次测试运行 (JSON 原始数据已入库)" % (results_dir, len(runs)))
    out.append("")
    out.append("## 0. 测试方法")
    out.append("")
    out.append("- **工具**: qml_memory_test (本仓库 src/), 用 Win32 GetProcessMemoryInfo + "
               "VirtualQueryEx 直接读进程内存。")
    out.append("- **虚拟内存**: 进程占用的地址空间 (MEM_COMMIT + MEM_RESERVE, 不含 MEM_FREE)。")
    out.append("- **提交量**: PrivateUsage, 即已经向系统承诺的物理页 (Task Manager 的提交大小)。")
    out.append("- **工作集**: 真正驻留在物理内存里的页; 采样前先 EmptyWorkingSet, "
               "把冷页换出后再统计, 得到真实占用而不是缓存。")
    out.append("- **日志探针**: 程序接管了 Qt 消息处理器, 每条 Qt 日志都带上当时的内存快照, "
               "可把 scenegraph/RHI 日志与内存变化对齐。")
    out.append("- **页面**: qml/MemoryTestItem.qml (50 个图元 + 20 段文本 + 200 个委托项)。")
    out.append("")

    out.extend(section_create_cost(runs))
    out.extend(section_release(runs))
    out.extend(section_cycles(runs))
    out.extend(section_process(runs))

    out.append("## 5. 原始数据")
    out.append("")
    for run in runs:
        out.append("- %s" % run.get("meta", {}).get("_file", "?"))
    out.append("")
    return "
".join(out) + "
"


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--results", default="results")
    parser.add_argument("--out", default=os.path.join("docs", "qml-memory-report.md"))
    args = parser.parse_args()

    text = build(args.results)
    out_dir = os.path.dirname(os.path.abspath(args.out))
    if out_dir:
        os.makedirs(out_dir, exist_ok=True)
    with open(args.out, "w", encoding="utf-8") as fp:
        fp.write(text)
    print("报告已生成: %s" % args.out)


if __name__ == "__main__":
    main()
