#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""10_blind_leak_test.py —— 盲测编排器

流程 (每一轮):
  1. harness 用 --leak-random <seed> 跑, 泄漏签名与量级由种子在进程内随机派生;
     真值写到 truth/gt.json, 工具链完全看不到这个文件。
  2. 工具链拿到的只有: harness 的脱敏报告 + memtrack 的分配记录。
     然后跑 analyze_alloc_trace.py 产出"工具结论"(summary.json)。
  3. 评分: verify_blind_leak.py 读真值 + 工具结论 + 对照组结论, 给这一轮打分。

对照组: 同一套页面脚本、同样阈值, 但 --leak-mode none (不注入任何泄漏)。
对照组只跑一次 (它与种子无关), 用于 C3 判别 —— 工具在无泄漏时也会报出
启动期的固定开销, 只看"有没有命中"没有意义, 必须看"比对照组多多少".

用法:
    python scripts/tools/10_blind_leak_test.py --seeds 12 --min-bytes 16384
"""

import argparse
import json
import os
import shutil
import subprocess
import sys
from datetime import datetime

try:
    sys.stdout.reconfigure(encoding="utf-8")
    sys.stderr.reconfigure(encoding="utf-8")
except Exception:
    pass

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
EXE = os.path.join(ROOT, "build", "bin", "multipage_harness.exe")
ANALYZE = os.path.join(ROOT, "scripts", "analyze_alloc_trace.py")
GRADER = os.path.join(ROOT, "scripts", "verify_blind_leak.py")
DEFAULT_SCRIPT = "home,list,gallery,heavy,home,list,gallery,heavy"

SIGNATURES = ["image", "component", "object", "window"]
BT = chr(96)


def run(cmd, timeout=900):
    p = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8",
                       errors="replace", timeout=timeout)
    return p.returncode, p.stdout, p.stderr


def analyze(trace, out_json, out_md):
    rc, so, se = run([sys.executable, ANALYZE, trace, "--json", out_json, "--md", out_md])
    if rc != 0:
        raise RuntimeError("analyze_alloc_trace.py 失败: %s" % se[-800:])
    with open(out_json, encoding="utf-8") as fp:
        return json.load(fp)


def harness_run(workdir, extra_args):
    os.makedirs(workdir, exist_ok=True)
    harness_json = os.path.join(workdir, "harness.json")
    trace = os.path.join(workdir, "trace.json")
    cmd = [EXE, "--script", DEFAULT_SCRIPT, "--interval-ms", "300",
           "--json", harness_json, "--alloc-trace", "--alloc-out", trace]
    cmd += extra_args
    rc, so, se = run(cmd)
    with open(os.path.join(workdir, "harness.log"), "w", encoding="utf-8") as fp:
        fp.write(so)
        fp.write("\n----- stderr -----\n")
        fp.write(se)
    if rc != 0:
        raise RuntimeError("harness 退出码 %d, 日志: %s" % (rc, workdir))
    return harness_json, trace


def check_blind(harness_json):
    """确认工具可见的报告没有泄露答案。"""
    problems = []
    with open(harness_json, encoding="utf-8") as fp:
        data = json.load(fp)
    if data.get("leakMode") != "<blinded>":
        problems.append("harness 报告 leakMode=%r, 期望 <blinded>" % data.get("leakMode"))
    return problems


def mb(n):
    return n / 1048576.0


def main():
    ap = argparse.ArgumentParser(description="盲测编排器")
    ap.add_argument("--seeds", type=int, default=12, help="跑多少个随机种子")
    ap.add_argument("--seed-start", type=int, default=0)
    ap.add_argument("--out", default=os.path.join(ROOT, "results", "blind"))
    ap.add_argument("--min-bytes", type=int, default=16384, help="memtrack 记录阈值")
    ap.add_argument("--reuse", action="store_true", help="复用已有结果, 只重新评分")
    args = ap.parse_args()

    if args.seeds < 1:
        ap.error("--seeds 必须为正数")

    if not os.path.exists(EXE):
        print("找不到 harness: %s (先跑 scripts/build.ps1)" % EXE, file=sys.stderr)
        return 2

    outdir = os.path.abspath(args.out)
    os.makedirs(outdir, exist_ok=True)
    started = datetime.now()

    # ---------------- 对照组 ----------------
    ctrl_dir = os.path.join(outdir, "control")
    ctrl_summary = os.path.join(ctrl_dir, "summary.json")
    if not (args.reuse and os.path.exists(ctrl_summary)):
        print("[control] 跑无泄漏对照组 ...")
        harness_json, trace = harness_run(
            ctrl_dir, ["--leak-mode", "none",
                       "--alloc-min-bytes", str(args.min_bytes)])
        analyze(trace, ctrl_summary, os.path.join(ctrl_dir, "summary.md"))
    with open(ctrl_summary, encoding="utf-8") as fp:
        ctrl = json.load(fp)
    ctrl_sites = sorted(ctrl.get("sites", []), key=lambda s: -s.get("liveBytes", 0))
    print("[control] 存活总额 %.2f MB, 噪声地板站点: %s (%.2f MB)"
          % (ctrl.get("totals", {}).get("liveBytes", 0) / 1048576.0,
             ctrl_sites[0]["site"] if ctrl_sites else "-",
             mb(ctrl_sites[0]["liveBytes"]) if ctrl_sites else 0))

    # ---------------- 盲测轮次 ----------------
    rounds = []
    grading_errors = []
    for i in range(args.seeds):
        seed = args.seed_start + i
        work = os.path.join(outdir, "seed%03d" % seed)
        truth_dir = os.path.join(work, "truth")
        tool_dir = os.path.join(work, "tool")
        os.makedirs(truth_dir, exist_ok=True)
        os.makedirs(tool_dir, exist_ok=True)
        gt = os.path.join(truth_dir, "gt.json")
        trace = os.path.join(tool_dir, "trace.json")
        harness_json = os.path.join(tool_dir, "harness.json")
        summary = os.path.join(tool_dir, "summary.json")
        score = os.path.join(work, "score.json")

        if not (args.reuse and os.path.exists(gt) and os.path.exists(trace)):
            print("[seed %d] 跑 harness ..." % seed)
            harness_json, trace = harness_run(
                tool_dir,
                ["--leak-random", str(seed), "--ground-truth-out", gt,
                 "--alloc-min-bytes", str(args.min_bytes)])
        else:
            if not os.path.exists(harness_json):
                harness_json = os.path.join(tool_dir, "harness.json")

        if not (args.reuse and os.path.exists(summary)):
            analyze(trace, summary, os.path.join(tool_dir, "summary.md"))

        with open(gt, encoding="utf-8") as fp:
            g = json.load(fp)
        problems = check_blind(harness_json)

        rc, so, se = run([sys.executable, GRADER,
                          "--ground-truth", gt,
                          "--summary", summary,
                          "--control-summary", ctrl_summary,
                          "--out", score])
        if rc != 0:
            detail = (se or so).strip()[-500:] or "退出码 %d" % rc
            grading_errors.append({"seed": seed, "error": detail})
            print("[seed %d] 评分失败: %s" % (seed, detail))
            continue
        with open(score, encoding="utf-8") as fp:
            s = json.load(fp)
        s["blindCheckProblems"] = problems
        if problems:
            s["verdict"] = "FAIL"
        with open(score, "w", encoding="utf-8") as fp:
            json.dump(s, fp, ensure_ascii=False, indent=2)

        rounds.append(s)
        print("[seed %d] 签名=%-9s 结论=%-7s %s" % (
            seed, g["signature"], s["verdict"],
            " ".join("%s=%s" % (k, "Y" if v["pass"] else "N") for k, v in s["checks"].items())))

    # ---------------- 汇总 ----------------
    n_pass = sum(1 for r in rounds if r["verdict"] == "PASS")
    matrix = {}
    for r in rounds:
        t = r["signature"]
        row = matrix.setdefault(t, {})
        for s in SIGNATURES:
            row.setdefault(s, {"hit": 0, "rounds": 0})
            row[s]["rounds"] += 1
            m = r["matrix"].get(s, {})
            if m.get("hit"):
                row[s]["hit"] += 1

    report = {
        "generatedAt": started.strftime("%Y-%m-%d %H:%M:%S"),
        "seeds": args.seeds,
        "minBytes": args.min_bytes,
        "script": DEFAULT_SCRIPT,
        "controlTotals": ctrl.get("totals", {}),
        "controlTopSites": [
            {"site": s["site"], "liveBytes": s["liveBytes"]} for s in ctrl_sites[:5]],
        "rounds": [
            {
                "seed": r["seed"], "signature": r["signature"], "params": r["params"],
                "verdict": r["verdict"],
                "checks": {k: v["pass"] for k, v in r["checks"].items()},
                "checkDetails": {k: v["detail"] for k, v in r["checks"].items()},
                "topSite": r["toolTopSites"][0] if r["toolTopSites"] else None,
                "blindCheckProblems": r.get("blindCheckProblems", []),
            }
            for r in rounds
        ],
        "gradingErrors": grading_errors,
        "passRate": n_pass / args.seeds,
        "confusionMatrix": matrix,
    }
    with open(os.path.join(outdir, "report.json"), "w", encoding="utf-8") as fp:
        json.dump(report, fp, ensure_ascii=False, indent=2)

    # ---- Markdown ----
    L = []
    L.append("# 盲测报告: 工具链能否在不知道答案的前提下定位未知泄漏")
    L.append("")
    L.append("- 生成时间: %s" % report["generatedAt"])
    L.append("- 轮次: %d (种子 %d..%d), 页面脚本: %s%s%s"
             % (args.seeds, args.seed_start, args.seed_start + args.seeds - 1,
                BT, DEFAULT_SCRIPT, BT))
    L.append("- memtrack 记录阈值: %d 字节" % args.min_bytes)
    L.append("- 工具链: memtrack (进程内分配归因) + analyze_alloc_trace.py (站点聚合)")
    L.append("- 评分标准: scripts/verify_blind_leak.py 里预注册的 RUBRIC 表 (跑分前写死)")
    L.append("")
    L.append("## 1. 判定标准 (预注册)")
    L.append("")
    L.append("| 判据 | 含义 |")
    L.append("|---|---|")
    L.append("| C1 命中 | 工具结论里存在存活站点, 其调用栈命中该签名预期的 (模块, 符号) |")
    L.append("| C2 量级 | image 用确定性倍数区间 [0.6, 1.6]; 其余用绝对下限 2 MB |")
    L.append("| C3 判别 | 同模块+符号的存活量 >= 对照组 1.5 倍, 且绝对增量 >= 1 MB |")
    L.append("| C4 排名 | 命中站点排在工具结论前 5 名 |")
    L.append("")
    L.append("## 2. 对照组 (无泄漏)")
    L.append("")
    L.append("无任何注入、脚本与盲测轮完全相同。工具仍然会报出这些站点 —— 它们是")
    L.append("进程启动期的固定开销, 是这套工具的**噪声地板**, 也是 C3 判别的基准。")
    L.append("")
    L.append("| 站点 | 存活 |")
    L.append("|---|---:|")
    for s in ctrl_sites[:5]:
        L.append("| %s%s%s | %.2f MB |" % (BT, s["site"], BT, mb(s["liveBytes"])))
    L.append("")
    L.append("## 3. 逐轮结果")
    L.append("")
    L.append("| seed | 真值签名 | 参数 | C1 | C2 | C3 | C4 | 结论 | 工具首要嫌疑 |")
    L.append("|---:|---|---|:-:|:-:|:-:|:-:|:--:|---|")
    for r in report["rounds"]:
        top = r["topSite"]["site"] if r["topSite"] else "-"
        L.append("| %s | %s | %s%s%s | %s | %s | %s | %s | **%s** | %s%s%s |" % (
            r["seed"], r["signature"], BT,
            json.dumps(r["params"], ensure_ascii=False), BT,
            "Y" if r["checks"]["C1_hit"] else "N",
            "Y" if r["checks"]["C2_magnitude"] else "N",
            "Y" if r["checks"]["C3_discrimination"] else "N",
            "Y" if r["checks"]["C4_rank"] else "N",
            r["verdict"], BT, top, BT))
    L.append("")
    for failure in grading_errors:
        L.append("- seed %d 评分失败：%s" % (failure["seed"], failure["error"]))
    L.append("")
    L.append("**通过率: %d / %d = %.1f%%**" % (n_pass, args.seeds, report["passRate"] * 100))
    L.append("")
    L.append("## 4. 混淆矩阵")
    L.append("")
    L.append("行 = 真值签名, 列 = 工具结论命中的签名 (命中且量级达标才计数)。")
    L.append("对角线高 = 工具在不知道答案的情况下, 每次都指对了地方。")
    L.append("")
    L.append(r"| 真值 \ 工具 | " + " | ".join(SIGNATURES) + " |")
    L.append("|---|" + "---:|" * len(SIGNATURES))
    for t in SIGNATURES:
        row = matrix.get(t, {})
        cells = []
        for s in SIGNATURES:
            cell = row.get(s, {"hit": 0, "rounds": 0})
            cells.append("%d/%d" % (cell["hit"], cell["rounds"]))
        L.append("| **%s** | " % t + " | ".join(cells) + " |")
    L.append("")
    L.append("## 5. 盲测完整性自检")
    L.append("")
    bad = [r for r in report["rounds"] if r.get("blindCheckProblems")]
    if bad:
        for r in bad:
            L.append("- seed %s 违规: %s" % (r["seed"], "; ".join(r["blindCheckProblems"])))
    else:
        L.append("- 全部 %d 轮的工具侧报告 leakMode 均为 <blinded>, 未泄露签名。" % len(report["rounds"]))
    L.append("- 真值文件写在 seed*/truth/gt.json, 工具链只读 seed*/tool/*。")
    L.append("")
    with open(os.path.join(outdir, "report.md"), "w", encoding="utf-8") as fp:
        fp.write("\n".join(L) + "\n")

    print("")
    print("通过率: %d/%d = %.1f%%" % (n_pass, args.seeds, report["passRate"] * 100))
    print("报告: %s" % os.path.join(outdir, "report.md"))
    return 0 if n_pass == args.seeds else 1


if __name__ == "__main__":
    sys.exit(main())
