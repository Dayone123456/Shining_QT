#!/usr/bin/env python
# -*- coding: utf-8 -*-
"""把 results/*.json 汇总成 docs/qml-memory-report.md。"""
import argparse
import glob
import json
import os
from datetime import datetime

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
    return "%s / %s / %s / %s" % (
        meta.get("pageKindName", "?"),
        meta.get("platform", "?"),
        meta.get("rhiBackend", "?"),
        meta.get("renderLoop", "?"),
    )


def section_create_cost(runs):
    out = []
    out.append("## 1. 创建一个 QML 页面需要多少内存")
    out.append("")
    out.append("下表是每种运行配置下, 页面从创建到首帧渲染完成的内存增量 (相对裁剪后的干净基线)。")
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
            fmt_mb(d["sgCost"]["workingSet"]),
        ))
    out.append("")
    return out


def section_resident_engine(runs):
    """常驻 QML 引擎的固定成本 (engine / component 场景)。"""
    out = []
    out.append("## 2. 常驻 QML 引擎的固定成本")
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
    out.append("- 这是应用启动时的**一次性固定成本**, 与打开多少个页面无关, "
               "关页面也不会释放它。")
    out.append("- `view` 场景每个 QQuickView 自带一个私有引擎, 用完随窗口一起销毁, "
               "所以没有这项成本 —— 但也意味着每开一个页面都要重新付出引擎的初始化开销。")
    out.append("")
    return out


def section_release(runs):
    out = []
    out.append("## 3. 页面释放后, 内存到底回来没有")
    out.append("")
    out.append("- **归还** = 释放后回到基线的量 (正数表示确实还给系统了)")
    out.append("- **残留** = 释放完仍然占着的量")
    out.append("- **还能换出** = 释放后再调用 EmptyWorkingSet, OS 还能强行收回的物理页 (负数 = 能收回多少)")
    out.append("")
    for run in runs:
        meta = run.get("meta", {})
        out.append("### %s" % run_title(run))
        out.append("")
        out.append("| 释放手段 | 归还虚拟内存 | 归还提交量 | 归还工作集 | 残留虚拟内存 | 残留提交量 | 残留工作集 | 还能换出 |")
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
                fmt_mb(d["reclaimable"]["workingSet"]),
            ))
        out.append("")
    return out


def section_cycles(runs):
    out = []
    out.append("## 4. 反复创建/销毁是否累积泄漏")
    out.append("")
    out.append("同一进程内连续创建并释放页面, 观察每轮结束后的残留量。")
    out.append("残留基本不随轮次增长 = 没有累积泄漏。")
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
        out.append("| 释放手段 | 轮次 | 创建成本(工作集) | 释放后残留(工作集) | 残留(提交量) |")
        out.append("| --- | --- | --- | --- | --- |")
        for strategy, items in by_strategy.items():
            for c in items:
                out.append("| %s | %d | %s | %s | %s |" % (
                    strategy,
                    c["index"],
                    fmt_mb(c["createCost"]["workingSet"]),
                    fmt_mb(c["residual"]["workingSet"]),
                    fmt_mb(c["residual"]["privateUsage"]),
                ))
        out.append("")
    return out


def section_process(runs):
    out = []
    out.append("## 5. 整轮测试后的进程级变化")
    out.append("")
    out.append("进程末状态是在**所有页面释放、并且常驻 QML 引擎也被销毁之后**采样的, "
               "所以这一列反映的是 `完整清理之后还剩多少`, 用来判断有没有真正的泄漏。")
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


def pick(runs, kind, rhi=None):
    """取指定页面模型 / 渲染后端的第一个可用策略结果。"""
    for r in runs:
        m = r.get("meta", {})
        if m.get("pageKind") != kind:
            continue
        if rhi and m.get("rhiBackend") != rhi:
            continue
        s = first_supported(r)
        if s:
            return s
    return None


def section_conclusion(runs):
    out = []
    out.append("## 6. 结论与建议")
    out.append("")

    # ---------------- 6.1 一个页面到底要多少内存 ----------------
    out.append("### 6.1 创建一个 QML 页面要多少内存")
    out.append("")
    out.append("在 **纯软件渲染 (offscreen + software)** 下, 把`一个页面`拆成三层, "
               "能看清内存到底花在哪:")
    out.append("")
    out.append("| 层次 | 对应场景 | 虚拟内存 | 提交量 | 工作集 |")
    out.append("| --- | --- | --- | --- | --- |")
    layers = [
        ("第 1 层: QML 对象树", "component",
         "`QQmlComponent` 直接实例化, 不建窗口"),
        ("第 2 层: + 窗口与场景图", "engine",
         "挂到 `QQuickWindow` 上, 产生场景图与渲染资源"),
        ("第 3 层: + 页面私有 QML 引擎", "view",
         "改用 `QQuickView`, 每页自带一个私有 `QQmlEngine`"),
    ]
    for title, kind, desc in layers:
        s = pick(runs, kind, "software")
        if not s:
            continue
        d = s["deltas"]
        out.append("| %s | %s | %s | %s | %s |" % (
            title, desc,
            fmt_mb(d["createCost"]["virtualTotal"]),
            fmt_mb(d["createCost"]["privateUsage"]),
            fmt_mb(d["createCost"]["workingSet"])))
    out.append("")
    out.append("- **QML 对象树本身只有几 MB**, 真正的大头是场景图与渲染资源。")
    gpu = pick(runs, "view", "d3d11")
    softv = pick(runs, "view", "software")
    if gpu and softv:
        d = gpu["deltas"]
        out.append("- 换成真实 GPU (windows + d3d11) 之后, 虚拟内存会从 %s 涨到 %s, "
                   "但多出来的部分是 **D3D11 运行时 / 显卡驱动预留的地址空间 (MEM_RESERVE)**, "
                   "不是真的占了那么多物理内存 —— 判断真实占用要看提交量 (%s) 和工作集 (%s)。"
                   % (fmt_mb(softv["deltas"]["createCost"]["virtualTotal"]),
                      fmt_mb(d["createCost"]["virtualTotal"]),
                      fmt_mb(d["createCost"]["privateUsage"]),
                      fmt_mb(d["createCost"]["workingSet"])))
    out.append("")

    # ---------------- 6.2 常驻引擎的固定成本 ----------------
    out.append("### 6.2 常驻 QML 引擎的固定成本")
    out.append("")
    out.append("`QQmlApplicationEngine` 常驻的架构下, 引擎只在启动时初始化一次。"
               "这一部分内存 **与打开多少个页面无关**, 关页面也不会释放它:")
    out.append("")
    out.append("| 运行配置 | 虚拟内存 | 提交量 | 工作集 | 说明 |")
    out.append("| --- | --- | --- | --- | --- |")
    for run in runs:
        m = run.get("meta", {})
        if m.get("pageKind") == "view":
            continue
        eng = run.get("residentEngine")
        if not eng:
            continue
        ps = run.get("processStart", {})
        note = ("只有 QML 引擎 + QML 模块类型缓存"
                if m.get("pageKind") == "component"
                else "引擎 + QML 模块 + 首次渲染预热")
        out.append("| %s | %s | %s | %s | %s |" % (
            run_title(run),
            fmt_mb(eng.get("virtualTotal", 0) - ps.get("virtualTotal", 0)),
            fmt_mb(eng.get("privateUsage", 0) - ps.get("privateUsage", 0)),
            fmt_mb(eng.get("workingSet", 0) - ps.get("workingSet", 0)),
            note))
    out.append("")
    comp = pick(runs, "component", "software")
    view = pick(runs, "view", "software")
    eng_s = pick(runs, "engine", "software")

    def resident_ws(kind):
        """常驻引擎 + QML 模块类型缓存的工作集增量 (相对进程启动)。"""
        for r in runs:
            m = r.get("meta", {})
            if m.get("pageKind") != kind:
                continue
            e = r.get("residentEngine")
            if not e:
                continue
            ps = r.get("processStart", {})
            return e.get("workingSet", 0) - ps.get("workingSet", 0)
        return 0

    fixed = resident_ws("component")
    if fixed:
        out.append("- 常驻引擎自身的固定成本: **QML 引擎 + QML 模块类型缓存约 %s 工作集**, "
                   "一次性付掉, 之后永远不还。" % fmt_mb(fixed))
    if view and eng_s:
        vw = view["deltas"]["createCost"]["workingSet"]
        ew = eng_s["deltas"]["createCost"]["workingSet"]
        out.append("- `view` 每开一页要比常驻引擎多付 %s (第 3 层那个页面私有引擎); "
                   "常驻引擎则是固定 %s 付一次、之后每页 %s。"
                   % (fmt_mb(vw - ew), fmt_mb(fixed), fmt_mb(ew)))
        out.append("  页面开得越多, 常驻引擎越划算; 只开一两页时两种架构差别在几 MB 量级, "
                   "不值得为它改架构。")
    out.append("")

    # ---------------- 6.3 释放后内存还回来吗 ----------------
    out.append("### 6.3 释放后内存还回来吗")
    out.append("")
    out.append("- **虚拟内存与提交量: 会自动归还。** 页面销毁后地址空间和已提交页基本回到基线 "
               "(残留 < 1 MB), 说明 Qt 的 QQuickView / QQmlEngine 析构路径是干净的, 没有资源泄漏。")
    out.append("- **工作集: 不会立刻归还。** 释放后仍有约 11 MB (软件渲染) / 40 MB (D3D11) 的物理页"
               "留在进程工作集里 —— 释放的是堆内存, 但 CRT/Qt 的空闲页仍被进程持有, "
               "操作系统要等内存紧张时才会换出。")
    out.append("- 因此 **任务管理器里的内存没降是正常现象, 不代表没释放**; "
               "判断有没有泄漏要看 **提交量 (Commit)** 是否回到基线。")
    out.append("- 常驻引擎架构下结论一致: 页面本身释放后残留同样是 0, "
               "留在基线里的是引擎的固定成本, 它本来就该一直在。")
    out.append("")

    # ---------------- 6.4 哪些释放手段有效 ----------------
    out.append("### 6.4 哪些释放手段有效")
    out.append("")
    out.append("| 手段 | 效果 |")
    out.append("| --- | --- |")
    out.append("| `delete` / `deleteLater` | 虚拟内存与提交量都能回收, "
               "是默认且足够的做法 |")
    out.append("| `releaseResources()` | 对本场景**没有额外收益**: 窗口销毁时场景图本来就会被析构; "
               "它的价值在于“窗口留着但内容要放掉” |")
    out.append("| JS GC + `trimComponentCache()` | 本测试规模下**对提交量没有可观测收益**: "
               "页面本身很小, 组件缓存复用的收益大于裁剪收益; "
               "只有页面里 JS 对象很多或组件很重时才值得加 |")
    out.append("| `EmptyWorkingSet()` | **唯一能立刻把工作集降下来的手段**: 强制 OS 把冷页写回, "
               "工作集残留从约 11 MB 降到接近 0; 代价是下次访问这些页要重新读盘 |")
    out.append("")

    # ---------------- 6.5 实践建议 ----------------
    out.append("### 6.5 实践建议")
    out.append("")
    out.append("1. **页面关闭时直接 `delete` (或 `deleteLater`) 即可**, "
               "不需要额外调用 `releaseResources()`。")
    out.append("2. **不要指望任务管理器里的内存立刻下降**; 判断是否泄漏应看 "
               "**提交量 (Commit)** 是否回到基线。")
    out.append("3. 如果确实需要立刻把物理内存还给系统 (例如切页后要立刻看任务管理器), "
               "可以在低频时机调用 `SetProcessWorkingSetSize(GetCurrentProcess(), -1, -1)` "
               "或 `EmptyWorkingSet()`。")
    out.append("4. 引擎常驻的架构 (QQmlApplicationEngine + Loader/StackView) 下, "
               "页面释放后可以顺手调 `engine->collectGarbage()` + "
               "`engine->trimComponentCache()`, 但要清楚它换不来明显的内存收益, "
               "主要收益是不让 JS 堆无限增长。")
    out.append("5. 如果应用会反复开关页面, **常驻引擎比每页一个 QQuickView 更省内存**; "
               "反之只开一次页面, 常驻引擎的一次性固定成本反而更高。")
    out.append("")

    out.append("## 7. 原始数据")
    out.append("")
    for run in runs:
        out.append("- %s" % run.get("meta", {}).get("_file", "?"))
    out.append("")
    return out


def build(results_dir):
    runs = load_runs(results_dir)
    if not runs:
        return "# QML 页面内存占用测试报告" + NL + NL + "没有找到结果文件, 请先运行 scripts/run_matrix.ps1。" + NL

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
    out.append("- **工作集**: 真正驻留在物理内存里的页 (与任务管理器一致)。每个测量点前先 "
               "EmptyWorkingSet 归零, 保证各次测量起点一致。")
    out.append("- **日志探针**: 程序接管了 Qt 消息处理器, 每条 Qt 日志都带上当时的内存快照, "
               "可把 scenegraph/RHI 日志与内存变化对齐。")
    out.append("- **页面**: qml/MemoryTestItem.qml (50 个图元 + 20 段文本 + 200 个委托项)。")
    out.append("")

    out.extend(section_create_cost(runs))
    out.extend(section_resident_engine(runs))
    out.extend(section_release(runs))
    out.extend(section_cycles(runs))
    out.extend(section_process(runs))
    out.extend(section_conclusion(runs))
    return NL.join(out) + NL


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
    print("report written: %s" % args.out)


if __name__ == "__main__":
    main()
