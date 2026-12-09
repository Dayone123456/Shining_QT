#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
11_compare_blind_runs.py -- 比对两次盲测跑批的产物, 判定"结论层"是否可复现。

为什么需要这个脚本
------------------
盲测报告里的原始字节数是**运行期观测值**: 进程布局 / ASLR / Qt 内部的一次性分配
每次都会变。所以两次跑批的 report.json / summary.json 不可能逐字节相同,
把"文件哈希对不上"直接当成"不可复现"是错的。

真正该拿来当复现性指标的是**结论层**:
    - 每轮的 verdict (PASS / FAIL)
    - 四条判据 C1/C2/C3/C4 逐条是否通过
    - 命中的 (模块, 符号) 站点
    - 混淆矩阵的**对角线**

这个脚本把这两层分开算清楚, 并把"非对角线抖动"单独列出来。
非对角线对运行期噪声敏感, 它被记录为**观察**, 不判为失败。

用法
----
    python scripts/tools/11_compare_blind_runs.py \
        --baseline results/blind \
        --replica  D:/other/clone/results/blind \
        [--seeds 32] [--out results/blind/repro_compare.json]

退出码
------
    0 = 结论层完全一致 (verdict / 四条判据 / 命中站点逐轮相同，矩阵对角线一致)
    2 = 结论层有差异 (至少一轮的 verdict / 判据 / 命中站点不同)
    1 = 用法或数据错误
"""

import argparse
import hashlib
import json
import os
import re
import sys

SIGNATURES = ("image", "component", "object", "window")
CHECK_KEYS = ("C1_hit", "C2_magnitude", "C3_discrimination", "C4_rank")
MB = 1048576.0


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as fp:
        for chunk in iter(lambda: fp.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def collect_files(root):
    out = {}
    for dirpath, _dirs, names in os.walk(root):
        for name in names:
            full = os.path.join(dirpath, name)
            rel = os.path.relpath(full, root).replace(os.sep, "/")
            out[rel] = full
    return out


def load_json(path):
    with open(path, "r", encoding="utf-8-sig") as fp:
        return json.load(fp)


def normalize_pattern(rel):
    key = re.sub(r"seed\d+", "seedNNN", rel)
    key = re.sub(r"^control/", "seedNNN/", key)
    return key


def mb(value):
    return float(value or 0) / MB


def compare_files(base_files, repl_files):
    common = sorted(set(base_files) & set(repl_files))
    identical, differ = [], []
    for rel in common:
        if sha256_file(base_files[rel]) == sha256_file(repl_files[rel]):
            identical.append(rel)
        else:
            differ.append(rel)
    same_groups, diff_groups = {}, {}
    for rel in identical:
        same_groups.setdefault(normalize_pattern(rel), []).append(rel)
    for rel in differ:
        diff_groups.setdefault(normalize_pattern(rel), []).append(rel)
    return {
        "baseOnly": sorted(set(base_files) - set(repl_files)),
        "replicaOnly": sorted(set(repl_files) - set(base_files)),
        "common": len(common),
        "identicalCount": len(identical),
        "differCount": len(differ),
        "identicalPatterns": dict((k, len(v)) for k, v in sorted(same_groups.items())),
        "differPatterns": dict((k, len(v)) for k, v in sorted(diff_groups.items())),
    }


def compare_rounds(base_root, repl_root, seeds):
    rows = []
    for i in range(seeds):
        bp = os.path.join(base_root, "seed%03d" % i, "score.json")
        rp = os.path.join(repl_root, "seed%03d" % i, "score.json")
        if not (os.path.isfile(bp) and os.path.isfile(rp)):
            raise SystemExit("缺少 score.json: seed%03d (基线=%s 复现=%s)" % (i, bp, rp))
        b = load_json(bp)
        r = load_json(rp)
        same_checks = set(b["checks"]) == set(r["checks"]) and all(
            bool(b["checks"][k]["pass"]) == bool(r["checks"][k]["pass"])
            for k in b["checks"]
        )
        bm = b["matrix"][b["signature"]]
        rm = r["matrix"][r["signature"]]
        overlap = []
        for sig in SIGNATURES:
            hb = bool(b["matrix"][sig].get("hit"))
            hr = bool(r["matrix"][sig].get("hit"))
            if hb != hr:
                overlap.append({
                    "signature": sig,
                    "baselineHit": hb,
                    "replicaHit": hr,
                    "baselineMB": round(mb(b["matrix"][sig].get("liveBytes")), 2),
                    "replicaMB": round(mb(r["matrix"][sig].get("liveBytes")), 2),
                    "controlMB": round(mb(b["matrix"][sig].get("controlLiveBytes")), 2),
                })
        lb = float(bm.get("liveBytes") or 0)
        lr = float(rm.get("liveBytes") or 0)
        delta = (abs(lr - lb) / lb) if lb else 0.0
        rows.append({
            "seed": i,
            "signature": b["signature"],
            "verdictSame": b["verdict"] == r["verdict"],
            "checksSame": same_checks,
            "siteSame": (bm.get("site") or "") == (rm.get("site") or ""),
            "baselineSite": bm.get("site") or "",
            "replicaSite": rm.get("site") or "",
            "baselineMB": round(mb(lb), 2),
            "replicaMB": round(mb(lr), 2),
            "deltaPct": round(delta * 100, 2),
            "overlap": overlap,
        })
    return rows


def compare_matrix(base_root, repl_root):
    b = load_json(os.path.join(base_root, "report.json"))["confusionMatrix"]
    r = load_json(os.path.join(repl_root, "report.json"))["confusionMatrix"]
    rows = []
    for idx, t in enumerate(SIGNATURES):
        lb = [int(b.get(t, {}).get(s, {}).get("hit", 0) or 0) for s in SIGNATURES]
        lr = [int(r.get(t, {}).get(s, {}).get("hit", 0) or 0) for s in SIGNATURES]
        rows.append({
            "trueSignature": t,
            "baseline": lb,
            "replica": lr,
            "rowSame": lb == lr,
            "diagonalSame": lb[idx] == lr[idx],
        })
    return rows


def control_floor(root, top=3):
    path = os.path.join(root, "control", "summary.json")
    if not os.path.isfile(path):
        return []
    sites = load_json(path).get("sites", [])
    sites = sorted(sites, key=lambda s: -float(s.get("liveBytes") or 0))
    return [{"site": s.get("site"), "mb": round(mb(s.get("liveBytes")), 2)} for s in sites[:top]]


def percentile(values, q):
    if not values:
        return 0.0
    ordered = sorted(values)
    pos = min(int(round(q * (len(ordered) - 1))), len(ordered) - 1)
    return ordered[pos]


def main(argv=None):
    ap = argparse.ArgumentParser(description="比对两次盲测跑批的产物")
    ap.add_argument("--baseline", required=True, help="基线 results/blind 目录")
    ap.add_argument("--replica", required=True, help="复现 results/blind 目录")
    ap.add_argument("--seeds", type=int, default=32, help="轮次(默认 32)")
    ap.add_argument("--out", default=None, help="把比对结果写成 JSON")
    args = ap.parse_args(argv)

    for label, root in (("基线", args.baseline), ("复现", args.replica)):
        if not os.path.isdir(root):
            raise SystemExit("%s目录不存在: %s" % (label, root))

    base_files = collect_files(args.baseline)
    repl_files = collect_files(args.replica)
    file_cmp = compare_files(base_files, repl_files)
    rows = compare_rounds(args.baseline, args.replica, args.seeds)
    matrix = compare_matrix(args.baseline, args.replica)

    verdict_same = sum(1 for x in rows if x["verdictSame"])
    checks_same = sum(1 for x in rows if x["checksSame"])
    site_same = sum(1 for x in rows if x["siteSame"])
    diag_same = sum(1 for x in matrix if x["diagonalSame"])
    row_same = sum(1 for x in matrix if x["rowSame"])

    deltas = [x["deltaPct"] for x in rows]
    overlaps = [x for x in rows if x["overlap"]]
    base_floor = control_floor(args.baseline)
    repl_floor = control_floor(args.replica)

    print("=" * 72)
    print("盲测产物比对: 基线 vs 复现")
    print("  基线: %s" % os.path.abspath(args.baseline))
    print("  复现: %s" % os.path.abspath(args.replica))
    print("=" * 72)

    print("")
    print("---- 文件级 ----")
    print("  同名文件 %d, 其中逐字节相同 %d, 不同 %d" % (
        file_cmp["common"], file_cmp["identicalCount"], file_cmp["differCount"]))
    if file_cmp["identicalPatterns"]:
        print("  逐字节相同的文件模式:")
        for k, v in file_cmp["identicalPatterns"].items():
            print("     %-42s x%d" % (k, v))
    if file_cmp["differPatterns"]:
        print("  不同的文件模式 (运行期观测值, 预期会抖):")
        for k, v in file_cmp["differPatterns"].items():
            print("     %-42s x%d" % (k, v))
    if file_cmp["baseOnly"] or file_cmp["replicaOnly"]:
        print("  仅基线有: %d   仅复现有: %d" % (
            len(file_cmp["baseOnly"]), len(file_cmp["replicaOnly"])))
        for rel in file_cmp["baseOnly"]:
            print("     仅基线: %s" % rel)
        for rel in file_cmp["replicaOnly"]:
            print("     仅复现: %s" % rel)

    print("")
    print("---- 结论层 (可复现指标) ----")
    print("  verdict 逐轮相同      : %d/%d" % (verdict_same, len(rows)))
    print("  四条判据逐轮相同      : %d/%d" % (checks_same, len(rows)))
    print("  命中站点逐轮相同      : %d/%d" % (site_same, len(rows)))
    print("  混淆矩阵对角线一致行数: %d/%d" % (diag_same, len(matrix)))
    for x in rows:
        if not (x["verdictSame"] and x["checksSame"] and x["siteSame"]):
            print("     seed %02d (%s): verdict同=%s 判据同=%s 站点同=%s | 基线 %s | 复现 %s" % (
                x["seed"], x["signature"], x["verdictSame"], x["checksSame"], x["siteSame"],
                x["baselineSite"] or "-", x["replicaSite"] or "-"))

    print("")
    print("---- 混淆矩阵对照 ----")
    for m in matrix:
        flag = "一致" if m["rowSame"] else ("仅非对角线有差异" if m["diagonalSame"] else "对角线有差异")
        print("  %-10s 基线 %s | 复现 %s   <= %s" % (
            m["trueSignature"], m["baseline"], m["replica"], flag))
    print("  整行一致 %d/%d 行" % (row_same, len(matrix)))

    print("")
    print("---- 对照组噪声地板 (无泄漏进程, 工具仍会报出来的启动期开销) ----")
    for tag, floor in (("基线", base_floor), ("复现", repl_floor)):
        print("  %s: %s" % (tag, " | ".join("%s %.2fMB" % (s["site"], s["mb"]) for s in floor)))

    print("")
    print("---- 存活量偏差 (结论可复现, 原始字节数只是当次观测值) ----")
    print("  中位数 %.2f%%, 90 分位 %.2f%%, 最大 %.2f%%" % (
        percentile(deltas, 0.5), percentile(deltas, 0.9), max(deltas) if deltas else 0.0))
    print("  偏差 >15%% 的轮次: %d" % sum(1 for d in deltas if d > 15.0))
    top = sorted(rows, key=lambda x: -x["deltaPct"])[:5]
    for x in top:
        print("     seed %02d %-10s 基线 %8.2f MB -> 复现 %8.2f MB  偏差 %6.2f%%" % (
            x["seed"], x["signature"], x["baselineMB"], x["replicaMB"], x["deltaPct"]))

    print("")
    print("---- 非对角线重叠 (记录为观察, 不判为失败) ----")
    if not overlaps:
        print("  无")
    for x in overlaps:
        for o in x["overlap"]:
            print("  seed %02d (%s): %s 命中 %s -> %s | 基线 %.2f MB / 复现 %.2f MB / 判别对照 %.2f MB" % (
                x["seed"], x["signature"], o["signature"],
                o["baselineHit"], o["replicaHit"],
                o["baselineMB"], o["replicaMB"], o["controlMB"]))

    conclusion_same = (verdict_same == checks_same == site_same == len(rows)
                       and diag_same == len(matrix))
    print("")
    print("=" * 72)
    if conclusion_same:
        print("结论: 结论层完全一致 (verdict / 四条判据 / 命中站点逐轮相同，矩阵对角线一致)")
    else:
        print("结论: 结论层存在差异, 见逐轮结果和混淆矩阵")
    print("=" * 72)

    result = {
        "baseline": os.path.abspath(args.baseline),
        "replica": os.path.abspath(args.replica),
        "seeds": len(rows),
        "files": file_cmp,
        "rounds": rows,
        "matrix": matrix,
        "controlFloor": {"baseline": base_floor, "replica": repl_floor},
        "summary": {
            "verdictSame": verdict_same,
            "checksSame": checks_same,
            "siteSame": site_same,
            "diagonalSame": diag_same,
            "rowSame": row_same,
            "conclusionSame": conclusion_same,
            "deltaMedianPct": round(percentile(deltas, 0.5), 2),
            "deltaP90Pct": round(percentile(deltas, 0.9), 2),
            "deltaMaxPct": round(max(deltas) if deltas else 0.0, 2),
            "deltaOver15Count": sum(1 for d in deltas if d > 15.0),
            "overlapSeeds": [x["seed"] for x in overlaps],
        },
    }
    if args.out:
        out_dir = os.path.dirname(os.path.abspath(args.out))
        if out_dir and not os.path.isdir(out_dir):
            os.makedirs(out_dir)
        with open(args.out, "w", encoding="utf-8") as fp:
            json.dump(result, fp, ensure_ascii=False, indent=2)
        print("比对结果已写入: %s" % os.path.abspath(args.out))

    return 0 if conclusion_same else 2


if __name__ == "__main__":
    sys.exit(main())
