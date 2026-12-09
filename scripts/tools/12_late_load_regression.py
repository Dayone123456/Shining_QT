#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
12_late_load_regression.py —— memtrack "后加载 DLL" 的回归测试。

要证明的一件事
--------------
memtrack 原本只在启动时枚举一次已加载模块并改写它们的 IAT。注入之后才
LoadLibrary 进来的库 (插件、延迟加载的第三方 SDK) 的 IAT 槽位不会被改写,
它们的分配**完全不会出现在报告里** —— 报告看起来一切正常, 实际漏了一大片。

修法: 用 ntdll 的 LdrRegisterDllNotification, 在模块被加载的那一刻改写它的 IAT。

怎么测才算数
------------
光"跑一遍看看有没有记录"是不够的, 必须有负对照:

  1) 开启后加载监听 (MEMTRACK_WATCH_DLLS=1):
     期望 **能** 在报告里看到 late_load.dll 的分配帧
  2) 关闭后加载监听 (MEMTRACK_WATCH_DLLS=0):
     期望 **看不到** —— 这正是修复前的老行为

两条都成立, 才说明"抓到的那笔"确实是这个特性带来的, 而不是别的路径捡到的。

为了让"只有加载通知这一条路"生效, 测试里 MEMTRACK_FLUSH_SEC=0 (不开定时落盘,
也就没有"定期重新枚举一遍"的兜底), 逼着这条记录只能由加载通知捕获。

靶子为什么直接从 ntdll 导入 RtlAllocateHeap
--------------------------------------------
只有走 DLL 自己的 IAT 槽位才能被 IAT 改写捕获。如果靶子用 malloc,
分配会经由 ucrtbase 的 IAT 槽位 (进程启动时就已经被改写了), 那条路与
"后加载模块"无关, 测了等于没测。

用法
----
    python scripts/tools/12_late_load_regression.py
    python scripts/tools/12_late_load_regression.py --outdir results/late_load_regression
"""

import argparse
import json
import os
import subprocess
import sys
import time

DLL_MODULE = "late_load.dll"
ALLOC_BYTES = 8 * 1024 * 1024


def is_target_module(module):
    """符号化给出的模块名可能带也可能不带 .dll 后缀, 两种都认。"""
    name = (module or "").lower()
    if name.endswith(".dll"):
        name = name[:-4]
    return name == DLL_MODULE[:-4]


def repo_root():
    here = os.path.dirname(os.path.abspath(__file__))
    return os.path.abspath(os.path.join(here, "..", ".."))


def wait_for_text(path, needle, timeout):
    deadline = time.time() + timeout
    while time.time() < deadline:
        if os.path.isfile(path):
            try:
                with open(path, "r", encoding="utf-8", errors="replace") as fp:
                    if needle in fp.read():
                        return True
            except OSError:
                pass
        time.sleep(0.05)
    return False


def run_scenario(bin_dir, workdir, watch, alloc_bytes, free_after_ms=0,
                  via="direct", hook_gpa=True):
    tag = "watch_on" if watch else "watch_off"
    if free_after_ms > 0:
        tag = "watch_on_unload"
    if via == "gpa":
        tag = tag + ("_gpa_on" if hook_gpa else "_gpa_off")
    os.makedirs(workdir, exist_ok=True)
    go_file = os.path.join(workdir, tag + ".go")
    stop_file = os.path.join(workdir, tag + ".stop")
    stdout_path = os.path.join(workdir, tag + ".host.out")
    stderr_path = os.path.join(workdir, tag + ".host.err")
    trace_path = os.path.join(workdir, tag + ".trace.json")
    for path in (go_file, stop_file, trace_path):
        if os.path.exists(path):
            os.remove(path)

    env = os.environ.copy()
    env["MEMTRACK_WATCH_DLLS"] = "1" if watch else "0"
    env["MEMTRACK_HOOK_GETPROCADDRESS"] = "1" if hook_gpa else "0"
    env["MEMTRACK_MIN_BYTES"] = str(1024 * 1024)
    env["MEMTRACK_FLUSH_SEC"] = "0"          # 不开定时落盘 -> 没有"重新枚举"兜底
    env["MEMTRACK_OUT"] = trace_path
    env["MEMTRACK_SYMBOL_PATH"] = bin_dir    # PDB 与 DLL 同目录, 保证能符号化

    host = os.path.join(bin_dir, "late_load_host.exe")
    dll = os.path.join(bin_dir, DLL_MODULE)
    injector = os.path.join(bin_dir, "memtrack_inject.exe")
    memtrack = os.path.join(bin_dir, "MemTrack.dll")

    cmd = [host, "--dll", dll, "--go-file", go_file,
           "--stop-file", stop_file, "--bytes", str(alloc_bytes),
           "--via", via]
    if free_after_ms > 0:
        cmd += ["--free-after", str(free_after_ms)]
    out_fp = open(stdout_path, "wb")
    err_fp = open(stderr_path, "wb")
    proc = subprocess.Popen(cmd, stdout=out_fp, stderr=err_fp, env=env)
    error = None
    try:
        if not wait_for_text(stdout_path, "READY", 30):
            raise RuntimeError("宿主没有报 READY")
        r = subprocess.run([injector, str(proc.pid), memtrack],
                           capture_output=True, text=True, timeout=90)
        if r.returncode != 0:
            raise RuntimeError("注入失败: " + (r.stdout or "") + (r.stderr or ""))
        # 放行: 宿主此刻才去 LoadLibrary(late_load.dll) —— 这正是"后加载"
        open(go_file, "w").close()
        if not wait_for_text(stdout_path, "ALLOCATED", 30):
            raise RuntimeError("宿主没有报 ALLOCATED")
        if free_after_ms > 0:
            if not wait_for_text(stdout_path, "UNLOADED", 30):
                raise RuntimeError("宿主没有报 UNLOADED")
        time.sleep(1.0)
        r = subprocess.run([injector, str(proc.pid), "--stop"],
                           capture_output=True, text=True, timeout=90)
        if r.returncode != 0:
            raise RuntimeError("停止失败: " + (r.stdout or "") + (r.stderr or ""))
        time.sleep(0.5)
        open(stop_file, "w").close()
        try:
            proc.wait(timeout=30)
        except subprocess.TimeoutExpired:
            pass
    except Exception as exc:      # noqa: BLE001 - 回归脚本要把失败原因带出来
        error = str(exc)
    finally:
        if proc.poll() is None:
            proc.kill()
            try:
                proc.wait(timeout=10)
            except subprocess.TimeoutExpired:
                pass
        out_fp.close()
        err_fp.close()

    return {
        "tag": tag,
        "watchDlls": watch,
        "freeAfterMs": free_after_ms,
        "via": via,
        "hookGpa": hook_gpa,
        "tracePath": trace_path,
        "hostStdout": stdout_path,
        "hostStderr": stderr_path,
        "exitCode": proc.returncode,
        "error": error,
    }


def analyze(trace_path):
    if not os.path.isfile(trace_path):
        return None
    with open(trace_path, "r", encoding="utf-8-sig") as fp:
        data = json.load(fp)
    if not isinstance(data, dict) or not isinstance(data.get("allocations"), list):
        raise ValueError("trace 缺少有效的 allocations 列表")
    allocations = data["allocations"]
    has_module = any(f.get("module") for a in allocations for f in a.get("stack", []))
    hits = []
    for rec in allocations:
        for frame in rec.get("stack", []):
            if is_target_module(frame.get("module")):
                hits.append(rec)
                break
    site_keys = [s.get("key", "") for s in data.get("sites", [])]
    return {
        "watchDlls": data.get("watchDlls"),
        "dllLoadNotifications": data.get("dllLoadNotifications"),
        "lateModulesPatched": data.get("lateModulesPatched"),
        "unloadedModules": data.get("unloadedModules"),
        "records": len(allocations),
        "hasModuleField": has_module,
        "hitCount": len(hits),
        "hitBytes": sum(int(r.get("size", 0)) for r in hits),
        "hitLiveBytes": sum(int(r.get("size", 0)) for r in hits if not r.get("freed")),
        "siteKeys": [k for k in site_keys
                      if is_target_module(k.split("!")[0])],
    }


def main(argv=None):
    ap = argparse.ArgumentParser(description="memtrack 后加载 DLL 回归测试")
    ap.add_argument("--bin", default=None, help="工具目录 (默认 build\\bin)")
    ap.add_argument("--outdir", default=None, help="产物目录 (默认 results\\late_load_regression)")
    ap.add_argument("--bytes", type=int, default=ALLOC_BYTES, help="靶子分配字节数")
    args = ap.parse_args(argv)

    root = repo_root()
    bin_dir = args.bin or os.path.join(root, "build", "bin")
    outdir = args.outdir or os.path.join(root, "results", "late_load_regression")
    os.makedirs(outdir, exist_ok=True)

    required = ["late_load_host.exe", DLL_MODULE, "memtrack_inject.exe", "MemTrack.dll"]
    missing = [n for n in required if not os.path.isfile(os.path.join(bin_dir, n))]
    if missing:
        print("缺少产物: %s" % ", ".join(missing))
        print("先编译: powershell -ExecutionPolicy Bypass -File scripts\\build.ps1")
        return 1

    print("=" * 72)
    print("memtrack 后加载 DLL 回归测试")
    print("  工具目录: %s" % bin_dir)
    print("  产物目录: %s" % outdir)
    print("=" * 72)

    plans = [
        dict(watch=True, free_after=0, via="direct", gpa=True,
             label="开启后加载监听(靶子直接导入 ntdll)"),
        dict(watch=False, free_after=0, via="direct", gpa=True,
             label="关闭后加载监听(负对照)"),
        dict(watch=True, free_after=1500, via="direct", gpa=True,
             label="开启监听, 之后把那个 DLL 卸载掉"),
        dict(watch=True, free_after=0, via="gpa", gpa=True,
             label="后加载 DLL 用 GetProcAddress 取 ntdll 导出(拦截开启)"),
        dict(watch=True, free_after=0, via="gpa", gpa=False,
             label="同上, 但关闭 GetProcAddress 拦截(负对照)"),
    ]
    scenarios = []
    for plan in plans:
        print("")
        print("---- 场景: %s ----" % plan["label"])
        run = run_scenario(bin_dir, outdir, plan["watch"], args.bytes,
                           plan["free_after"], plan["via"], plan["gpa"])
        run["label"] = plan["label"]
        if run["error"]:
            print("  场景失败: %s" % run["error"])
            scenarios.append(dict(run, analysis=None))
            continue
        try:
            stat = analyze(run["tracePath"])
        except (OSError, ValueError) as exc:
            run["error"] = str(exc)
            print("  trace 读取失败: %s" % exc)
            scenarios.append(dict(run, analysis=None))
            continue
        run["analysis"] = stat
        if stat is None:
            print("  没有拿到 trace 文件: %s" % run["tracePath"])
            scenarios.append(run)
            continue
        print("  记录条数=%d  加载通知=%s  事后补改模块=%s  卸载=%s" % (
            stat["records"], stat["dllLoadNotifications"],
            stat["lateModulesPatched"], stat["unloadedModules"]))
        print("  late_load.dll 的分配帧: %d 条, 命中字节=%d (存活 %d)" % (
            stat["hitCount"], stat["hitBytes"], stat["hitLiveBytes"]))
        if stat["siteKeys"]:
            print("  归因站点: %s" % "; ".join(stat["siteKeys"][:5]))
        scenarios.append(run)

    # ---- 判定 ----
    print("")
    print("=" * 72)
    problems = []
    on = next((s for s in scenarios if s["watchDlls"]), None)
    off = next((s for s in scenarios if not s["watchDlls"]), None)

    on_stat = on["analysis"] if on else None
    off_stat = off["analysis"] if off else None

    if on is None or on.get("error"):
        problems.append("开启监听的场景没有跑成功")
    elif on_stat is None:
        problems.append("开启监听时没有产出 trace 文件")
    elif not on_stat["hasModuleField"]:
        problems.append("报告里没有 module 字段 (符号化不可用), 无法判定归属")
    elif on_stat["hitCount"] <= 0:
        problems.append("开启监听后仍没有捕获 late_load.dll 的分配 —— 加载通知路径没生效")
    elif on_stat["hitLiveBytes"] < args.bytes:
        problems.append("捕获到的字节数 %d 小于靶子分配的 %d" % (on_stat["hitLiveBytes"], args.bytes))

    if off is None or off.get("error"):
        problems.append("关闭监听的场景(负对照)没有跑成功")
    elif off_stat is None:
        problems.append("关闭监听的负对照缺少 trace")
    elif off_stat["hitCount"] > 0:
        problems.append("负对照里也抓到了 late_load.dll —— 说明这条记录不是本特性带来的, 判据无效")

    # 卸载场景: 核心是"还原 IAT 时不要往已释放的页面写", 崩了就是没处理干净
    unload = next((s for s in scenarios if s.get("freeAfterMs")), None)
    if unload is None or unload.get("error"):
        problems.append("卸载场景没有跑成功")
    else:
        code = unload.get("exitCode")
        if code is not None and code != 0:
            problems.append("卸载场景里宿主异常退出 (exit=%s) —— 很可能是在回写已卸载模块的槽位时崩了" % code)
        if unload.get("analysis") is None:
            problems.append("卸载场景没有产出 trace 文件 (宿主可能在落盘前就崩了)")
        else:
            ustat = unload["analysis"]
            if ustat.get("unloadedModules", 0) < 1:
                problems.append("卸载场景没有收到卸载通知 (unloadedModules=%s)" % ustat.get("unloadedModules"))
            if ustat.get("records", 0) < 1:
                problems.append("卸载场景里分配记录丢了")

    # GetProcAddress 路径: 正向要抓到, 负对照要抓不到
    gpa_on = next((s for s in scenarios
                   if s.get("via") == "gpa" and s.get("hookGpa")), None)
    gpa_off = next((s for s in scenarios
                    if s.get("via") == "gpa" and not s.get("hookGpa")), None)
    if gpa_on is None or gpa_on.get("error"):
        problems.append("GetProcAddress 路径的场景(拦截开启)没有跑成功")
    elif not gpa_on.get("analysis") or gpa_on["analysis"]["hitCount"] <= 0:
        problems.append("GetProcAddress 路径没抓到 —— GetProcAddress 拦截没生效")
    if gpa_off is None or gpa_off.get("error"):
        problems.append("GetProcAddress 路径的场景(拦截关闭)没有跑成功")
    elif gpa_off.get("analysis") is None:
        problems.append("关闭 GetProcAddress 拦截的负对照缺少 trace")
    elif gpa_off["analysis"]["hitCount"] > 0:
        problems.append("关闭 GetProcAddress 拦截后仍然抓到了 —— 负对照失效, 判据无效")

    verdict = "PASS" if not problems else "FAIL"
    summary = {
        "schema": "late-load-regression/1",
        "verdict": verdict,
        "allocBytes": args.bytes,
        "problems": problems,
        "scenarios": scenarios,
    }
    summary_path = os.path.join(outdir, "regression.json")
    with open(summary_path, "w", encoding="utf-8") as fp:
        json.dump(summary, fp, ensure_ascii=False, indent=2)

    md = []
    md.append("# memtrack 后加载 DLL 回归测试")
    md.append("")
    md.append("判定: **%s**" % verdict)
    md.append("")
    md.append("| 场景 | 靶子路径 | GetProcAddress 拦截 | 加载通知 | 事后补改模块 | 记录条数 | late_load.dll 分配帧 |")
    md.append("|---|---|---|---|---|---|---|")
    for s in scenarios:
        st = s.get("analysis") or {}
        md.append("| %s | %s | %s | %s | %s | %s | %s |" % (
            s.get("label", s["tag"]),
            "GetProcAddress" if s.get("via") == "gpa" else "直接导入 ntdll",
            "开" if s.get("hookGpa") else "关",
            st.get("dllLoadNotifications", "-"), st.get("lateModulesPatched", "-"),
            st.get("records", "-"), st.get("hitCount", "-")))
    md.append("")
    md.append("> 卸载场景里分配帧计数为 0 是预期的: 那个 DLL 已经被卸载, ")
    md.append("它的地址不再映射, 符号化时认不出模块名 —— 记录本身还在(记录条数仍为 1),")
    md.append("而且宿主没有崩, 说明还原 IAT 时没有往已释放的页面写。")
    md.append("")
    if problems:
        md.append("## 问题")
        md.append("")
        for p in problems:
            md.append("- %s" % p)
    else:
        md.append("后加载模块与 GetProcAddress 两条路径都抓到了, 对应的负对照都抓不到 —— 特性生效且判据有效。")
    md.append("")
    md_path = os.path.join(outdir, "regression.md")
    with open(md_path, "w", encoding="utf-8") as fp:
        fp.write("\n".join(md))

    print("")
    if problems:
        for p in problems:
            print("[FAIL] %s" % p)
    else:
        print("[PASS] 后加载模块与 GetProcAddress 两条路径都抓到了, 对应的负对照都抓不到")
    print("报告: %s" % md_path)
    print("      %s" % summary_path)
    print("=" * 72)
    return 0 if verdict == "PASS" else 1


if __name__ == "__main__":
    sys.exit(main())
