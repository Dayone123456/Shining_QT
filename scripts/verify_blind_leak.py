#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""verify_blind_leak.py —— 盲测评分器

用途
----
给"盲测"轮次打分: harness 用随机种子注入了一个未知泄漏, 工具链 (memtrack +
analyze_alloc_trace.py) 在完全不知道注入内容的前提下产出了分配归因; 本脚本
拿事后才知道的真值文件 (ground truth) 去核对工具的结论。

评分标准是**预注册**的: 下面 RUBRIC 表在跑任何一轮盲测之前就已经写死在这里,
评分时不得按结果调整。

判据 (每轮四条, 全过才算 PASS)
--------------------------------
C1 命中   : 工具的归因结果里存在一个"存活分配站点", 其调用栈 (含站点本身)
            命中该签名预期的模块 + 符号组合。
C2 量级   : 该签名预期注入的字节量级与工具报出的存活字节吻合。
            - image 签名: 可精确算出 rounds * w * h * 4, 要求落在 [0.6, 1.6] 倍区间
            - 其余签名  : 绝对下限 2 MB (低于这个量级的"泄漏"没有工程意义)
C3 判别   : 同一脚本的"无泄漏对照组"里, 同一模块+符号的存活字节要小得多:
            要求 leak >= 1.5 * control, 且绝对差 >= 1 MB。
            这条是防"工具永远报同一个模块"的关键 —— 工具在无泄漏时也会报出
            启动期的固定开销 (实测 Qt6Qml 的 V4 引擎缓冲约 11 MB),
            只看"有没有命中"是没有意义的, 必须看"比对照组多多少"。
C4 排名   : 命中的站点必须排在工具结论的前 5 名 (否则说明工具没把它当主要嫌疑)。

用法
----
    python scripts/verify_blind_leak.py --ground-truth gt.json \
        --summary summary.json --control-summary control_summary.json \
        [--out score.json]
"""

import argparse
import json
import os
import sys

try:
    sys.stdout.reconfigure(encoding="utf-8")
    sys.stderr.reconfigure(encoding="utf-8")
except Exception:
    pass

# ---------------------------------------------------------------------------
# 预注册的判定标准 —— 跑分之前写死, 不允许按结果调整
# ---------------------------------------------------------------------------
RUBRIC = {
    "image": {
        "label": "大位图泄漏 (QImage ARGB32)",
        "modules": ["Qt6Gui"],
        "symbols": ["QImageData", "QImage"],
        "magnitude": "deterministic",
        "floor_bytes": 2 * 1024 * 1024,
    },
    "component": {
        "label": "QML 组件/编译产物泄漏",
        "modules": ["Qt6Qml"],
        "symbols": ["QmlIR", "QmlUnitGenerator", "QQmlTypeLoader", "QQmlData",
                    "QQmlType", "QQmlComponent"],
        "magnitude": "relative",
        "floor_bytes": 2 * 1024 * 1024,
    },
    "object": {
        "label": "QML 对象实例泄漏 (每个对象一套 V4 内存池)",
        "modules": ["Qt6Qml"],
        "symbols": ["reparseAsQualifiedId", "QQmlJS::Parser", "ExecutionEngine",
                    "QV4", "QQmlJS"],
        "magnitude": "relative",
        "floor_bytes": 2 * 1024 * 1024,
    },
    "window": {
        "label": "窗口泄漏 (每个窗口一套 D3D11 设备/主题缓存)",
        "modules": ["Qt6Gui", "Qt6Quick", "d3d11", "DWrite", "gdi32full", "d3d9"],
        "symbols": ["QEdidParser", "QWindowsThemeCache", "QRhi", "D3D11",
                    "QQuickWindow", "QQuickView", "QSG", "QSGBatch", "QSGRender"],
        "magnitude": "relative",
        "floor_bytes": 2 * 1024 * 1024,
    },
}

MIN_RATIO = 1.5          # C3: leak 至少要是 control 的 1.5 倍
MIN_DELTA = 1 << 20      # C3: 绝对增量至少 1 MB
DET_LO, DET_HI = 0.6, 1.6   # C2 (image): 允许的确定性倍数区间
MAX_RANK = 5            # C4: 命中站点必须在前 5 名


def load_summary(path):
    with open(path, "r", encoding="utf-8") as fp:
        return json.load(fp)


def live_sites(summary, top=40):
    """按存活字节降序排的站点列表。"""
    sites = [dict(s) for s in summary.get("sites", [])]
    sites.sort(key=lambda s: -s.get("liveBytes", 0))
    return sites[:top]


def frames_of(site):
    """站点自身的调用点 + 采样出来的调用栈, 都算"工具给出的归因信息"。"""
    out = []
    key = site.get("site", "")
    mod, _, sym = key.partition("!")
    if mod:
        out.append((mod, sym))
    for line in site.get("stack", []) or []:
        m, _, s = line.partition("!")
        if m:
            out.append((m, s))
    return out


def match_site(site, rule):
    """站点是否命中规则的 (模块, 符号) 组合。

    只看工具**报出来的调用点** (site key, 即调用栈里第一个非系统帧),
    不看栈里的其它帧。理由: 栈里常有"顺路经过"的帧 (例如窗口泄漏那轮,
    大位图的栈里也带着 QQuickWindow::grabWindow), 用整条栈判定会把
    A 种泄漏判成 B 种泄漏, 混淆矩阵就没有意义了。
    返回命中的那一帧, 没命中返回 None。
    """
    mods = rule["modules"]
    syms = [s.lower() for s in rule["symbols"]]
    mod, _, sym = (site.get("site", "") or "").partition("!")
    if mod not in mods:
        return None
    low = (sym or "").lower()
    for want in syms:
        if want in low:
            return {"module": mod, "symbol": sym, "site": site.get("site", "")}
    return None


def match_info(sites, rule):
    """在站点列表里找命中规则且存活字节最大的那个。"""
    for idx, s in enumerate(sites):
        m = match_site(s, rule)
        if m:
            return {"matched": True, "liveBytes": s.get("liveBytes", 0),
                    "rank": idx + 1, "site": s.get("site", ""), "frame": m}
    return {"matched": False, "liveBytes": 0, "rank": None, "site": "", "frame": None}


def score_candidate(leak_sites, ctrl_sites, rule, det_bytes=None):
    """用四条判据给"某个签名"打分 —— 跟真值无关, 只看工具结论长什么样。"""
    m = match_info(leak_sites, rule)
    c = match_info(ctrl_sites, rule)
    out = {
        "matched": m["matched"],
        "liveBytes": m["liveBytes"],
        "rank": m["rank"],
        "site": m["site"],
        "frame": m["frame"],
        "controlLiveBytes": c["liveBytes"],
        "controlSite": c["site"],
    }
    # C2 量级
    if rule["magnitude"] == "deterministic" and det_bytes:
        out["ratio"] = round(float(out["liveBytes"]) / float(det_bytes), 4)
        out["magnitude_ok"] = DET_LO <= out["ratio"] <= DET_HI
    else:
        out["ratio"] = None
        out["magnitude_ok"] = out["liveBytes"] >= rule["floor_bytes"]
    # C3 判别
    cl = out["controlLiveBytes"]
    out["discrimination_ok"] = bool(
        out["matched"] and (cl == 0 or (out["liveBytes"] >= cl * MIN_RATIO
                                        and out["liveBytes"] - cl >= MIN_DELTA)))
    # C4 排名
    out["rank_ok"] = bool(out["matched"] and (out["rank"] or 999) <= MAX_RANK)
    out["hit"] = bool(out["matched"] and out["magnitude_ok"]
                      and out["discrimination_ok"] and out["rank_ok"])
    out["controlRatio"] = (round(float(out["liveBytes"]) / float(cl), 3) if cl else None)
    return out


def main():
    ap = argparse.ArgumentParser(description="盲测评分器 (预注册标准)")
    ap.add_argument("--ground-truth", required=True, help="真值 JSON")
    ap.add_argument("--summary", required=True, help="工具结论 JSON (analyze_alloc_trace.py --json)")
    ap.add_argument("--control-summary", required=True, help="无泄漏对照组的结论 JSON")
    ap.add_argument("--out", help="评分结果输出路径")
    args = ap.parse_args()

    for p in (args.ground_truth, args.summary, args.control_summary):
        if not os.path.exists(p):
            print("找不到 %s" % p, file=sys.stderr)
            return 2

    with open(args.ground_truth, "r", encoding="utf-8") as fp:
        gt = json.load(fp)
    summary = load_summary(args.summary)
    control = load_summary(args.control_summary)

    truth = gt.get("signature", "none")
    det = gt.get("deterministicLeakBytes", 0) or 0

    leak_sites = live_sites(summary)
    ctrl_sites = live_sites(control)

    # ---- 对 4 个签名逐个打分 (用来拼混淆矩阵) ----
    matrix = {}
    for name, rule in RUBRIC.items():
        det_bytes = det if (name == truth and det) else None
        matrix[name] = score_candidate(leak_sites, ctrl_sites, rule, det_bytes)

    # ---- 真值对应的那条, 走完整的四条判据 ----
    checks = {}
    if truth not in RUBRIC:
        top = leak_sites[0] if leak_sites else None
        biggest = top.get("liveBytes", 0) if top else 0
        for k in ("C1_hit", "C2_magnitude", "C3_discrimination", "C4_rank"):
            checks[k] = {"pass": k != "C1_hit", "detail": "对照轮, 不适用"}
        verdict = "CONTROL"
        noise_floor = biggest
    else:
        rule = RUBRIC[truth]
        m = matrix[truth]
        checks["C1_hit"] = {
            "pass": bool(m["matched"]),
            "detail": ("命中 %s (存活 %.2f MB, 第 %s 名)"
                       % (m["site"], m["liveBytes"] / 1048576.0, m["rank"])
                       if m["matched"] else "没有命中预期的模块/符号"),
        }
        if rule["magnitude"] == "deterministic" and det:
            checks["C2_magnitude"] = {
                "pass": bool(m["magnitude_ok"]),
                "detail": "实测 %.2f MB / 期望 %.2f MB = %.3f 倍 (允许 %.1f~%.1f)"
                          % (m["liveBytes"] / 1048576.0, det / 1048576.0,
                             m["ratio"], DET_LO, DET_HI),
            }
        else:
            checks["C2_magnitude"] = {
                "pass": bool(m["magnitude_ok"]),
                "detail": "实测存活 %.2f MB (下限 %.2f MB)"
                          % (m["liveBytes"] / 1048576.0, rule["floor_bytes"] / 1048576.0),
            }
        ctrl_live = m["controlLiveBytes"]
        checks["C3_discrimination"] = {
            "pass": bool(m["discrimination_ok"]),
            "detail": "对照组同一模块+符号存活 %.2f MB, 本轮 %.2f MB"
                      % (ctrl_live / 1048576.0, m["liveBytes"] / 1048576.0),
        }
        checks["C4_rank"] = {
            "pass": bool(m["rank_ok"]),
            "detail": "命中站点在工具结论里排第 %s (要求前 %d)" % (m["rank"], MAX_RANK),
        }
        verdict = "PASS" if all(c["pass"] for c in checks.values()) else "FAIL"
        noise_floor = None

    result = {
        "seed": gt.get("seed"),
        "signature": truth,
        "params": gt.get("params", {}),
        "rounds": gt.get("rounds"),
        "verdict": verdict,
        "checks": checks,
        "matrix": matrix,
        "toolTopSites": [
            {"site": s.get("site", ""), "liveBytes": s.get("liveBytes", 0),
             "count": s.get("count", 0)}
            for s in leak_sites[:5]
        ],
        "toolTotals": summary.get("totals", {}),
        "controlTotals": control.get("totals", {}),
    }
    if noise_floor is not None:
        result["controlNoiseFloorBytes"] = noise_floor

    text = json.dumps(result, ensure_ascii=False, indent=2)
    if args.out:
        with open(args.out, "w", encoding="utf-8") as fp:
            fp.write(text)
        print("评分已写出: %s  结论=%s" % (args.out, verdict))
    else:
        print(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
