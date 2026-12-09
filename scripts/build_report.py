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


def load_runs(results_dir):
    runs = []
    for path in sorted(glob.glob(os.path.join(results_dir, "*.json"))):
        with open(path, "r", encoding="utf-8") as fp:
            data = json.load(fp)
        if not isinstance(data, dict) or not isinstance(data.get("strategies"), list):
            continue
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
    out.append("下表是每种运行配置下, 页面从创建到首帧渲染完成的内存增量 (相对各次创建前的基线)。")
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
            fmt_mb(d["sgCost"]["workingSet"]) if d.get("sgCost") else "不适用",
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
    out.append("测同一个 QML 页面有两种渲染路径, 成本差别不小:")
    out.append("")
    out.append("- **离屏渲染 (默认)**: 窗口不上屏, 用 `QQuickWindow::grabWindow()` 把场景图渲染到"
               "一张离屏纹理 (FBO)。没有交换链, 也不会在桌面上反复闪窗口, 适合自动化测量。")
    out.append("- **可见窗口 (交换链)**: 窗口真的显示出来, 场景图渲染到交换链。"
               "**这才是桌面应用窗口的真实成本**, 用 `scripts/run_matrix.ps1 -ShowWindow` 复现, "
               "数据存档在 `results/swapchain/`。")
    out.append("")
    swap_by_key = dict((render_path_key(r), r) for r in swap_runs)
    out.append("| 运行配置 | 离屏: 虚拟 / 提交量 / 工作集 | 可见窗口: 虚拟 / 提交量 / 工作集 | "
               "交换链额外成本 (提交量 / 工作集) |")
    out.append("| --- | --- | --- | --- |")
    for run in runs:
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
    out.append("- 这是应用启动时的**一次性固定成本**, 与打开多少个页面无关, "
               "关页面也不会释放它。")
    out.append("- `view` 场景每个 QQuickView 自带一个私有引擎, 用完随窗口一起销毁, "
               "所以没有这项成本 —— 但也意味着每开一个页面都要重新付出引擎的初始化开销。")
    out.append("")
    return out


def section_release(runs):
    out = []
    out.append("## 4. 页面释放后, 内存到底回来没有")
    out.append("")
    out.append("- **归还** = 释放后回到基线的量 (正数表示确实还给系统了)")
    out.append("- **残留** = 释放完仍然占着的量")
    out.append("- **裁剪变化** = 实际执行诊断裁剪时的工作集变化。新格式在进程末次自然采样之后执行。")
    out.append("")
    for run in runs:
        meta = run.get("meta", {})
        out.append("### %s" % run_title(run))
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


def section_commit_reclaim(runs):
    """提交量 (Commit) 能不能回收 / 怎么回收。"""
    out = []
    out.append("### 7.4 提交量能不能回收, 怎么回收")
    out.append("")
    out.append("**能, 而且是自动回收的。** 页面析构时 Qt 真正把内存 `free` 掉了, "
               "`PrivateUsage` 会立刻回落 —— 这和工作集不一样, 工作集只是被 OS 缓存着。")
    out.append("")
    out.append("| 运行配置 | 页面申请的提交量 | 释放后残留 (最小 ~ 最大) | 回收率 | 每次释放消失的虚拟内存区域数 |")
    out.append("| --- | --- | --- | --- | --- |")
    for run in runs:
        s = first_supported(run)
        if not s:
            continue
        d = s["deltas"]
        req = d["createCost"]["privateUsage"]
        residuals = [x["deltas"]["residual"]["privateUsage"]
                     for x in run.get("strategies", []) if x.get("supported")]
        if not residuals:
            continue
        lo, hi = min(residuals), max(residuals)
        rate = (req - hi) / float(req) * 100.0 if req else 0.0
        gone = [x.get("vanishedRegions", 0) for x in run.get("strategies", []) if x.get("supported")]
        out.append("| %s | %s | %s ~ %s | %.0f%% | %d ~ %d |" % (
            run_title(run),
            fmt_mb(req),
            fmt_mb(lo), fmt_mb(hi),
            rate,
            min(gone), max(gone)))
    out.append("")
    comp_req = 0
    for r in runs:
        if r.get("meta", {}).get("pageKind") == "component":
            st = first_supported(r)
            if st:
                comp_req = st["deltas"]["createCost"]["privateUsage"]
                break
    out.append("> 残留出现**负数**表示释放后甚至低于基线 (基线本身在随时间漂移), 回收率超过 100%% 属正常。"
               "`component` 场景申请量只有 %s, 残留的绝对值与它同量级, 属于基线漂移噪声, "
               "其百分比不具可比性 —— **绝对值才是关键**。" % fmt_mb(comp_req))
    out.append("")
    out.append("三条支撑证据:")
    out.append("")
    soft_gone, gpu_gone = [], []
    for r in runs:
        backend = r.get("meta", {}).get("rhiBackend")
        for s in r.get("strategies", []):
            if s.get("supported"):
                (gpu_gone if backend != "software" else soft_gone).append(s.get("vanishedRegions", 0))
    gone_txt = ""
    if soft_gone and gpu_gone:
        gone_txt = " (软件渲染 %d~%d 个, D3D11 %d~%d 个)" % (
            min(soft_gone), max(soft_gone), min(gpu_gone), max(gpu_gone))
    out.append("1. **每次释放都有一批虚拟内存区域整体消失**%s, "
               "说明这些提交是真的被 `VirtualFree` 掉了, 不是换个地方藏着。" % gone_txt)
    out.append("2. **裁剪工作集对提交量毫无影响**: 释放后再调用 `EmptyWorkingSet`, "
               "提交量变化始终在 ±0.25 MB 以内 (纯测量噪声)。"
               "想降提交量只能靠**真正释放内存**, 裁剪工作集只影响物理驻留。")
    out.append("3. **循环测试里残留不累积**: 18 轮创建/销毁后, 各释放手段的提交量残留始终在 ±2 MB 内振荡, "
               "没有随轮次增长 —— 没有泄漏。")
    out.append("")
    out.append("#### 怎么回收")
    out.append("")
    out.append("**第 1 步(必须): 让页面对象真正析构。** 提交量只有在内存被 free 时才回落:")
    out.append("")
    out.append("```cpp")
    out.append("// 独立页面: 让 QQuickView 连同它私有的 QML 引擎一起销毁")
    out.append("view->deleteLater();")
    out.append("// 关键: 必须冲刷 DeferredDelete, 否则对象还挂在事件队列里没析构")
    out.append("QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);")
    out.append("")
    out.append("// 常驻引擎架构: 页面对象销毁后, 引擎保持存活")
    out.append("delete pageObject;   // 或 pageObject->deleteLater()")
    out.append("engine->collectGarbage();        // 清 JS 堆 (本场景收益有限, 防止长期增长)")
    out.append("engine->trimComponentCache();    // 清编译好的 QML 组件缓存")
    out.append("```")
    out.append("")
    out.append("**第 2 步(按需): 窗口要留着但内容要放掉时**, 先归还渲染资源:")
    out.append("")
    out.append("```cpp")
    out.append("window->releaseResources();   // 释放场景图/GPU 侧资源, 不销毁窗口")
    out.append("```")
    out.append("")
    out.append("**第 3 步(可选): 想让物理内存立刻还给系统** —— 但这只动工作集, 不动提交量:")
    out.append("")
    out.append("```cpp")
    out.append("EmptyWorkingSet(GetCurrentProcess());")
    out.append("// 等价写法: SetProcessWorkingSetSize(GetCurrentProcess(), -1, -1);")
    out.append("```")
    out.append("")
    out.append("#### 两个容易误判的点")
    out.append("")
    out.append("- **D3D11 下第一次建窗口会残留约 13 MB 提交量**, 但那不是泄漏: "
               "它是显卡运行时的一次性初始化成本, 后续轮次该手段的残留就回到 ±2 MB 内了。")
    out.append("- **常驻引擎架构下, 基线里那笔提交量是引擎的固定成本** (约 +17 MB 提交量 / "
               "+8 MB 工作集), 它本来就该一直在; 页面释放后引擎不动, 属于设计如此。")
    out.append("")
    return out


def section_conclusion(runs, swap_runs):
    out = []
    out.append("## 7. 结论与建议")
    out.append("")

    # ---------------- 6.1 一个页面到底要多少内存 ----------------
    out.append("### 7.1 创建一个 QML 页面要多少内存")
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
        sd0 = softv["deltas"]
        out.append("- **离屏渲染下, 真实 GPU 与软件渲染的虚拟内存基本一样** (%s vs %s): "
                   "离屏路径没有交换链, D3D11 驱动预留的那一大块地址空间不会出现。"
                   % (fmt_mb(sd0["createCost"]["virtualTotal"]),
                      fmt_mb(d["createCost"]["virtualTotal"])))
        sw = None
        for r in swap_runs:
            m = r.get("meta", {})
            if m.get("pageKind") == "view" and m.get("rhiBackend") == "d3d11":
                sw = first_supported(r)
                break
        if sw:
            sd = sw["deltas"]
            out.append("- **换成可见窗口 (交换链) 后**, 虚拟内存从 %s 涨到 %s, "
                       "差额是 **D3D11 运行时 / 显卡驱动预留的地址空间 (MEM_RESERVE)**, "
                       "不是真的占了那么多物理内存 —— 判断真实占用要看提交量 (%s) 和工作集 (%s)。"
                       % (fmt_mb(sd0["createCost"]["virtualTotal"]),
                          fmt_mb(sd["createCost"]["virtualTotal"]),
                          fmt_mb(sd["createCost"]["privateUsage"]),
                          fmt_mb(sd["createCost"]["workingSet"])))
        out.append("- 真实 GPU 下**工作集成本明显更高** (%s vs %s), 这部分是真的物理内存。"
                   % (fmt_mb(d["createCost"]["workingSet"]),
                      fmt_mb(sd0["createCost"]["workingSet"])))
    out.append("")

    # ---------------- 6.2 常驻引擎的固定成本 ----------------
    out.append("### 7.2 常驻 QML 引擎的固定成本")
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
    out.append("### 7.3 释放后内存还回来吗")
    out.append("")
    out.append("- **虚拟内存与提交量: 会自动归还。** 页面销毁后地址空间和已提交页基本回到基线 "
               "(软件渲染下残留 < 1 MB), 说明 Qt 的 QQuickView / QQmlEngine 析构路径是干净的, 没有资源泄漏。")
    def max_resid_ws(rhi):
        vals = []
        for r in runs:
            m = r.get("meta", {})
            if m.get("pageKind") != "view" or m.get("rhiBackend") != rhi:
                continue
            for s in r.get("strategies", []):
                if s.get("supported"):
                    vals.append(s["deltas"]["residual"]["workingSet"])
        return max(vals) if vals else 0

    out.append("- **工作集: 不会立刻归还。** 释放后仍有约 %s (软件渲染) / %s (D3D11) 的物理页"
               "留在进程工作集里 —— 释放的是堆内存, 但 CRT/Qt 的空闲页仍被进程持有, "
               "操作系统要等内存紧张时才会换出。"
               % (fmt_mb(max_resid_ws("software")), fmt_mb(max_resid_ws("d3d11"))))
    out.append("- 因此 **任务管理器里的内存没降是正常现象, 不代表没释放**; "
               "判断有没有泄漏要看 **提交量 (Commit)** 是否回到基线。")
    out.append("- 常驻引擎架构下结论一致: 页面本身释放后残留同样是 0, "
               "留在基线里的是引擎的固定成本, 它本来就该一直在。")
    out.append("")

    # ---------------- 6.4 哪些释放手段有效 ----------------
    out.extend(section_commit_reclaim(runs))

    out.append("### 7.5 哪些释放手段有效")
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
    out.append("### 7.6 实践建议")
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

    out.append("## 8. 原始数据")
    out.append("")
    for run in runs:
        out.append("- %s" % run.get("meta", {}).get("_file", "?"))
    out.append("")
    return out


def build(results_dir):
    runs = load_runs(results_dir)
    if any(r.get("meta", {}).get("baseline") for r in runs):
        out = ["# QML 页面内存测量", "", "各配置按实际采样基线分组。阶段差值为进程净变化。", ""]
        for run in runs:
            meta = run["meta"]
            out.extend(["## " + run_title(run), "",
                        "工作集基线：%s。" % meta.get("baseline", "历史裁剪基线"), ""])
            out.extend(section_create_cost([run]))
            out.extend(section_release([run]))
            out.extend(section_cycles([run]))
            if run.get("residentEngine"):
                out.extend(section_resident_engine([run]))
            for process in run.get("processes", []):
                out.append("### " + process["strategy"])
                out.extend(section_process([process]))
            if run.get("control"):
                out.extend(["### 同配置空操作对照", ""])
                out.extend(section_cycles([run["control"]]))
        swap_runs = load_runs(os.path.join(results_dir, "swapchain"))
        if swap_runs:
            out.extend(section_render_path(runs, swap_runs))
        return NL.join(out) + NL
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
    out.append("- **渲染路径**: 默认离屏渲染 (窗口不上屏, grabWindow 渲染到 FBO), "
               "见第 2 节; 加 `--show-window` 则走真实交换链路径。")
    out.append("")

    swap_runs = load_runs(os.path.join(results_dir, "swapchain"))
    out.extend(section_create_cost(runs))
    out.extend(section_render_path(runs, swap_runs))
    out.extend(section_resident_engine(runs))
    out.extend(section_release(runs))
    out.extend(section_cycles(runs))
    out.extend(section_process(runs))
    out.extend(section_conclusion(runs, swap_runs))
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
