#!/usr/bin/env python
# -*- coding: utf-8 -*-
"""把 results/*.json 汇总成 docs/qml-memory-report.md。"""
import argparse
import glob
import json
import os
import sys
from datetime import datetime

# Windows 控制台默认是 GBK/cp936, 直接 print 中文再被管道读取会变成乱码。
# 强制 stdout/stderr 用 UTF-8 输出。
try:
    sys.stdout.reconfigure(encoding="utf-8")
    sys.stderr.reconfigure(encoding="utf-8")
except Exception:
    pass

NL = chr(10)


def mb(value):
    return value / (1024.0 * 1024.0)


def fmt_mb(value):
    v = mb(value)
    sign = "+" if v >= 0 else ""
    return "%s%.2f MB" % (sign, v)


def first_supported(run):
    for s in run.get("strategies", []):
        if s.get("supported"):
            return s
    return None


def load_runs(results_dir, files=None):
    runs = []
    paths = glob.glob(os.path.join(results_dir, "*.json")) if files is None else files
    for path in sorted(paths):
        try:
            with open(path, "r", encoding="utf-8-sig") as fp:
                data = json.load(fp)
        except (ValueError, UnicodeError) as exc:
            if files is not None:
                raise ValueError("本批测量文件无法解析: %s" % path) from exc
            print("跳过无法解析的 JSON: %s (%s)" % (path, exc), file=sys.stderr)
            continue
        if not isinstance(data, dict) or not isinstance(data.get("strategies"), list):
            continue
        data.setdefault("meta", {})["_file"] = os.path.basename(path)
        runs.append(data)
    return runs


def run_title(run):
    meta = run.get("meta", {})
    title = "%s / %s / %s / %s" % (
        meta.get("pageKindName", "?"),
        meta.get("platform", "?"),
        meta.get("rhiBackend", "?"),
        meta.get("renderLoop", "?"),
    )
    if meta.get("control"):
        return title + " / 空操作对照"
    if run.get("strategy"):
        return title + " / " + run["strategy"]
    return title


def section_create_cost(runs):
    out = []
    out.append("## 1. 创建一个 QML 页面需要多少内存")
    out.append("")
    out.append("每个配置展示第一个已测策略的进程增量，基线取自第 0 节对应配置。")
    if any("baseline" not in r["meta"] for r in runs):
        out.append("历史样本在强制裁剪工作集后取基线；无窗口模型的创建终点是实例化后的采样点。")
    if any("baseline" in r["meta"] for r in runs):
        out.append("新格式按记录的工作集基线取样，无窗口模型以实例化完成为终点。")
    out.append("")
    out.append("| 运行配置 | 虚拟内存 | 提交量 | 工作集 | 其中: QML 对象树 | 其中: 场景图/渲染 |")
    out.append("| --- | --- | --- | --- | --- | --- |")
    for run in runs:
        meta = run.get("meta", {})
        s = first_supported(run)
        if not s:
            continue
        d = s["deltas"]
        out.append("| %s | %s | %s | %s | %s | %s |" % (
            run_title(run),
            fmt_mb(d["createCost"]["virtualTotal"]),
            fmt_mb(d["createCost"]["privateUsage"]),
            fmt_mb(d["createCost"]["workingSet"]),
            fmt_mb(d["qmlCost"]["workingSet"]),
            fmt_mb(d["sgCost"]["workingSet"]) if meta.get("pageKind") != "component" and d.get("sgCost") else "不适用",
        ))
    out.append("")
    return out


def render_path_key(run):
    m = run.get("meta", {})
    return tuple(m.get(k) for k in ("pageKind", "platform", "rhiBackend", "renderLoop",
                                    "baseline", "warmupCycles", "measureCycles", "settleMs", "control"))


def section_render_path(runs, swap_runs):
    """离屏渲染 vs 可见窗口 (交换链) 两条渲染路径的成本对比。"""
    out = []
    out.append("## 2. 两种渲染路径: 离屏渲染 vs 可见窗口")
    out.append("")
    out.append("配对同配置、同基线、同预热条件的离屏与可见窗口运行，表内列出进程净变化。")
    out.append("")
    swap_by_key = dict((render_path_key(r), r) for r in swap_runs)
    out.append("| 运行配置 | 离屏: 虚拟 / 提交量 / 工作集 | 可见窗口: 虚拟 / 提交量 / 工作集 | "
               "可见窗口与离屏差值 (提交量 / 工作集) |")
    out.append("| --- | --- | --- | --- |")
    for run in runs:
        if run["meta"].get("pageKind") == "component" or run["meta"].get("renderPath") == "window":
            continue
        s1 = first_supported(run)
        if not s1:
            continue
        d1 = s1["deltas"]["createCost"]
        other = swap_by_key.get(render_path_key(run))
        s2 = first_supported(other) if other else None
        if s2:
            d2 = s2["deltas"]["createCost"]
            out.append("| %s | %s / %s / %s | %s / %s / %s | %s / %s |" % (
                run_title(run),
                fmt_mb(d1["virtualTotal"]), fmt_mb(d1["privateUsage"]), fmt_mb(d1["workingSet"]),
                fmt_mb(d2["virtualTotal"]), fmt_mb(d2["privateUsage"]), fmt_mb(d2["workingSet"]),
                fmt_mb(d2["privateUsage"] - d1["privateUsage"]),
                fmt_mb(d2["workingSet"] - d1["workingSet"])))
        else:
            out.append("| %s | %s / %s / %s | (无对照数据) | - |" % (
                run_title(run),
                fmt_mb(d1["virtualTotal"]), fmt_mb(d1["privateUsage"]), fmt_mb(d1["workingSet"])))
    out.append("")
    out.append("两条路径的差值包含窗口、渲染后端和驱动的进程级开销。")
    out.append("")
    return out


def section_resident_engine(runs):
    """常驻 QML 引擎的固定成本 (engine / component 场景)。"""
    out = []
    out.append("## 3. 常驻 QML 引擎的固定成本")
    out.append("")
    out.append("engine / component 两种页面模型共用同一个**常驻** QQmlEngine (模拟 "
               "QQmlApplicationEngine 常驻的应用架构)。下表是引擎加载完 QML 模块之后、"
               "相对于进程启动时的增量。")
    out.append("")
    out.append("| 运行配置 | 虚拟内存 | 提交量 | 工作集 |")
    out.append("| --- | --- | --- | --- |")
    rows = 0
    for run in runs:
        if run.get("meta", {}).get("pageKind") == "view":
            continue
        eng = run.get("residentEngine")
        if not eng:
            continue
        ps = run.get("processStart", {})
        rows += 1
        out.append("| %s | %s | %s | %s |" % (
            run_title(run),
            fmt_mb(eng.get("virtualTotal", 0) - ps.get("virtualTotal", 0)),
            fmt_mb(eng.get("privateUsage", 0) - ps.get("privateUsage", 0)),
            fmt_mb(eng.get("workingSet", 0) - ps.get("workingSet", 0)),
        ))
    if rows == 0:
        out.append("| (本次数据没有常驻引擎采样) | - | - | - |")
    out.append("")
    out.append("该差值也包含预热期间加载的模块与运行库开销。")
    out.append("")
    return out


def section_release(runs):
    out = []
    out.append("## 4. 页面释放后, 内存到底回来没有")
    out.append("")
    out.append("- **归还** = 创建完成的读数减去释放后的读数，正数表示该进程指标下降。")
    out.append("- **残留** = 释放后的读数减去创建前基线。")
    out.append("")
    for run in runs:
        meta = run.get("meta", {})
        out.append("### %s" % run_title(run))
        out.append("")
        if "baseline" in meta:
            out.append("裁剪变化取自进程末次自然采样后的诊断裁剪。")
        else:
            out.append("历史口径的裁剪变化为本策略释放后的裁剪工作集减去释放后的原始工作集。")
        out.append("")
        out.append("| 释放手段 | 归还虚拟内存 | 归还提交量 | 归还工作集 | 残留虚拟内存 | 残留提交量 | 残留工作集 | 裁剪变化 |")
        out.append("| --- | --- | --- | --- | --- | --- | --- | --- |")
        for s in run.get("strategies", []):
            if not s.get("supported"):
                out.append("| %s | 不支持 | - | - | - | - | - | - |" % s.get("name"))
                continue
            d = s["deltas"]
            out.append("| %s | %s | %s | %s | %s | %s | %s | %s |" % (
                s.get("name"),
                fmt_mb(d["returned"]["virtualTotal"]),
                fmt_mb(d["returned"]["privateUsage"]),
                fmt_mb(d["returned"]["workingSet"]),
                fmt_mb(d["residual"]["virtualTotal"]),
                fmt_mb(d["residual"]["privateUsage"]),
                fmt_mb(d["residual"]["workingSet"]),
                fmt_mb(d["reclaimable"]["workingSet"]) if d.get("reclaimable") else "未采集",
            ))
        out.append("")
    return out


def section_cycles(runs):
    out = []
    out.append("## 5. 反复创建/销毁是否累积泄漏")
    out.append("")
    out.append("同一进程内连续创建并释放页面, 观察每轮结束后的残留量。")
    out.append("结合释放后私有提交量的绝对值、空操作对照与存活分配栈判断持续增长。")
    out.append("")
    for run in runs:
        meta = run.get("meta", {})
        cycles = run.get("cycles", [])
        if not cycles:
            continue
        by_strategy = {}
        for c in cycles:
            by_strategy.setdefault(c["strategy"], []).append(c)
        out.append("### %s" % run_title(run))
        out.append("")
        out.append("| 释放手段 | 轮次 | 创建成本(工作集) | 释放后残留(工作集) | 残留(提交量) | 释放后私有提交量 |")
        out.append("| --- | --- | --- | --- | --- | --- |")
        for strategy, items in by_strategy.items():
            for c in items:
                out.append("| %s | %d | %s | %s | %s | %.2f MB |" % (
                    strategy,
                    c["index"],
                    fmt_mb(c["createCost"]["workingSet"]),
                    fmt_mb(c["residual"]["workingSet"]),
                    fmt_mb(c["residual"]["privateUsage"]),
                    mb(c["afterRelease"]["privateUsage"]),
                ))
        out.append("")
    return out


def section_process(runs):
    out = []
    out.append("## 6. 整轮测试后的进程级变化")
    out.append("")
    out.append("进程末状态包含运行库、分配器缓存与测量记录。结合空操作对照及存活分配栈解释差值。")
    out.append("")
    out.append("| 运行配置 | 虚拟内存变化 | 提交量变化 | 工作集变化 | 线程变化 |")
    out.append("| --- | --- | --- | --- | --- |")
    for run in runs:
        start = run.get("processStart", {})
        end = run.get("processEnd", {})
        out.append("| %s | %s | %s | %s | %d |" % (
            run_title(run),
            fmt_mb(end.get("virtualTotal", 0) - start.get("virtualTotal", 0)),
            fmt_mb(end.get("privateUsage", 0) - start.get("privateUsage", 0)),
            fmt_mb(end.get("workingSet", 0) - start.get("workingSet", 0)),
            end.get("threadCount", 0) - start.get("threadCount", 0),
        ))
    out.append("")
    return out


def section_conclusion(runs):
    out = ["## 7. 结论与建议", "", "### 7.1 创建与释放的进程增量", "",
           "下表范围取自各配置中实际完成的释放策略。", "",
           "| 配置 | 已测策略 | 创建私有提交增量 | 创建工作集增量 | 释放后私有提交残留 |",
           "| --- | ---: | --- | --- | --- |"]
    def span(values):
        return "%s 至 %s" % (fmt_mb(min(values)), fmt_mb(max(values)))
    for run in runs:
        measured = [row["deltas"] for row in run["strategies"] if row["supported"]]
        if not measured:
            out.append("| %s | 0 | 未采集 | 未采集 | 未采集 |" % run_title(run))
            continue
        out.append("| %s | %d | %s | %s | %s |" % (
            run_title(run), len(measured), span([d["createCost"]["privateUsage"] for d in measured]),
            span([d["createCost"]["workingSet"] for d in measured]),
            span([d["residual"]["privateUsage"] for d in measured])))
    out.extend(["", "### 7.2 常驻引擎与渲染路径", "",
                "第 3 节的引擎样本还包含预热期间加载的模块。比较渲染路径时，使用第 2 节中配置相同的配对行。", "",
                "### 7.3 多轮释放与空操作对照", "",
                "| 配置 | 策略 | 轮数 | 末轮减首轮释放后私有提交量 |",
                "| --- | --- | ---: | --- |"])
    for run in runs:
        for series in [run] + ([run["control"]] if run.get("control") else []):
            groups = {}
            for c in series.get("cycles", []):
                groups.setdefault(c["strategy"], []).append(c)
            for key, cycles in groups.items():
                cycles = sorted(cycles, key=lambda c: c["index"])
                drift = cycles[-1]["afterRelease"]["privateUsage"] - cycles[0]["afterRelease"]["privateUsage"]
                out.append("| %s | %s | %d | %s |" % (
                    run_title(series), key, len(cycles), fmt_mb(drift) if len(cycles) > 1 else "仅一轮"))
    out.extend(["", "### 7.4 提交量回收", "",
                "在第 4 节按同一策略比较创建与释放读数。释放后私有提交量下降表示进程净提交减少。"
                "地址区间消失数和工作集裁剪量分别描述地址布局与物理驻留。", "",
                "### 7.5 释放策略比较", "",
                "只比较实际执行且采样条件相同的策略。单次策略差异需结合重复运行的波动范围判断。", "",
                "### 7.6 实践建议", "",
                "如果多轮释放后的绝对私有提交量持续上升，先与同轮数的空操作对照比较，再检查存活分配栈。"
                "若主要变化来自工作集，可在单独的裁剪基线试验中量化重新驻留开销。", "",
                "## 8. 原始数据", ""])
    out.extend("- " + run["meta"]["_file"] for run in runs)
    return out + [""]


def build(results_dir, files=None):
    runs = load_runs(results_dir, files)
    if not runs:
        raise ValueError("本批次没有可用测量，已保留原报告")

    out = ["# QML 页面内存占用测试报告", ""]
    if any("baseline" not in r["meta"] for r in runs):
        out.extend(["> 历史测量口径：表中标为“历史裁剪基线”的配置使用同进程顺序策略和强制裁剪基线。"
                    "无窗口场景的首帧差值、未实际执行的策略以及进程末残留均不宜用作页面归因。", ""])
    out.extend(["## 0. 测试方法", "",
           "工作集为进程当前驻留页总量，私有提交量取自 PrivateUsage。"
           "虚拟地址占用包含 MEM_RESERVE 与 MEM_COMMIT。阶段差值覆盖整个测量进程。", "",
           "| 配置 | 工作集基线 | 预热轮数 | 每策略循环数 | 静默时间（ms） |",
           "| --- | --- | ---: | ---: | ---: |"])
    for run in runs:
        m = run["meta"]
        out.append("| %s | %s | %s | %s | %s |" % (
            run_title(run), {"trimmed": "强制裁剪", "natural": "自然驻留"}.get(m.get("baseline"), "历史裁剪基线"),
            m.get("warmupCycles", "未记录"), m.get("measureCycles", "未记录"), m.get("settleMs", "未记录")))
    out.append("")
    for run in runs:
        for warning in run.get("warnings", []):
            out.append("- %s：%s" % (run_title(run), warning))
    out.append("")
    swap_runs = load_runs(os.path.join(results_dir, "swapchain"))
    out.extend(section_create_cost(runs))
    out.extend(section_render_path(runs, swap_runs))
    out.extend(section_resident_engine(runs))
    out.extend(section_release(runs))
    cycle_runs = list(runs)
    processes = []
    for run in runs:
        control = run.get("control")
        if control:
            cycle_runs.append(control)
        processes.extend(run.get("processes") or [run])
        if control:
            processes.append(control)
    out.extend(section_cycles(cycle_runs))
    out.extend(section_process(processes))
    out.extend(section_conclusion(runs))
    return NL.join(out) + NL


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--results", default="results")
    parser.add_argument("--out", default=os.path.join("docs", "qml-memory-report.md"))
    parser.add_argument("--files", nargs="*", help="只汇总本批实际完成的 JSON")
    args = parser.parse_args()

    try:
        text = build(args.results, args.files)
    except ValueError as exc:
        parser.exit(1, "%s\n" % exc)
    out_dir = os.path.dirname(os.path.abspath(args.out))
    if out_dir:
        os.makedirs(out_dir, exist_ok=True)
    with open(args.out, "w", encoding="utf-8") as fp:
        fp.write(text)
    print("report written: %s" % args.out)


if __name__ == "__main__":
    main()
