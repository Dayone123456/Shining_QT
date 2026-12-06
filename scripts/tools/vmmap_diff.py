# -*- coding: utf-8 -*-
"""vmmap_diff.py —— 对比两份 VMMap CSV 快照, 找出"哪些区域长大了"

VMMap 的命令行 (取自官方 Vmmap.chm / Command Line Options):
    vmmap [-64] [-p <pid or process name> [outputfile]] [-o inputfile]
指定 outputfile 时 VMMap 扫描完就退出, 所以可以无头跑:
    vmmap.exe -accepteula -p 1234 snap.csv
扩展名决定格式: 不带扩展名 -> .mmp (原生, 可回读做 Show Changes);
.csv -> CSV; 其它扩展名 -> .txt。

CSV 结构 (本机实测, 单位是 KB):
    第 1 段: 进程名 / PID
    第 2 段: 汇总表, 表头 "Type","Size","Committed","Private","Total WS",...
              行如 "Heap","210,560","185,952",...
    第 3 段: 明细表, 表头 "Address","Type","Size","Committed","Private",...,"Protection","Details"
              行如 "0000000010000000","Image","4,728",...,"Read","D:\...\Resource.dll"

用法:
    python scripts/tools/vmmap_diff.py a.csv b.csv --md out.md
    python scripts/tools/vmmap_diff.py a.csv b.csv --top 25
"""

import argparse
import csv
import io
import re
import sys
from collections import OrderedDict

BT = chr(96)

NUM_RE = re.compile(r"^[\d,]+$")


def to_int(text):
    if text is None:
        return None
    text = text.strip().strip('"')
    if not text:
        return None
    if not NUM_RE.match(text):
        return None
    return int(text.replace(",", ""))


def human_kb(kb):
    if kb is None:
        return "-"
    b = kb * 1024.0
    if b >= 1 << 30:
        return "%.2f GB" % (b / float(1 << 30))
    if b >= 1 << 20:
        return "%.2f MB" % (b / float(1 << 20))
    if b >= 1 << 10:
        return "%.2f KB" % (b / float(1 << 10))
    return "%d B" % b


def parse(path):
    with open(path, "r", encoding="utf-8-sig", errors="replace", newline="") as fh:
        rows = list(csv.reader(fh))
    rows = [r for r in rows if any((c or "").strip() for c in r)]

    summary = OrderedDict()
    details = []
    section = None
    summary_cols = None
    detail_cols = None

    for r in rows:
        head = (r[0] or "").strip()
        if head == "Type" and len(r) > 3:
            section = "summary"
            summary_cols = [c.strip() for c in r]
            continue
        if head == "Address":
            section = "detail"
            detail_cols = [c.strip() for c in r]
            continue
        if section == "summary" and summary_cols:
            rec = {}
            for i, c in enumerate(summary_cols):
                rec[c] = r[i] if i < len(r) else ""
            t = rec.get("Type", "").strip()
            if t and t.lower() != "type":
                summary[t] = {
                    "size": to_int(rec.get("Size")),
                    "committed": to_int(rec.get("Committed")),
                    "private": to_int(rec.get("Private")),
                    "total_ws": to_int(rec.get("Total WS")),
                    "blocks": to_int(rec.get("Blocks")),
                }
        elif section == "detail" and detail_cols:
            rec = {}
            for i, c in enumerate(detail_cols):
                rec[c] = r[i] if i < len(r) else ""
            addr = rec.get("Address", "").strip()
            if not addr:
                continue
            details.append({
                "addr": addr,
                "type": rec.get("Type", "").strip(),
                "size": to_int(rec.get("Size")),
                "committed": to_int(rec.get("Committed")),
                "private": to_int(rec.get("Private")),
                "protection": rec.get("Protection", "").strip(),
                "details": rec.get("Details", "").strip(),
            })

    return summary, details


def aggregate(details):
    """按 (类型, 保护属性, Details) 聚合提交量"""
    agg = OrderedDict()
    for d in details:
        key = (d["type"], d["protection"], d["details"])
        e = agg.setdefault(key, {"committed": 0, "private": 0, "size": 0, "count": 0})
        e["committed"] += d["committed"] or 0
        e["private"] += d["private"] or 0
        e["size"] += d["size"] or 0
        e["count"] += 1
    return agg


def main():
    ap = argparse.ArgumentParser(description="VMMap 快照对比")
    ap.add_argument("a")
    ap.add_argument("b")
    ap.add_argument("--top", type=int, default=25)
    ap.add_argument("--md", default="")
    ap.add_argument("--quiet", action="store_true")
    args = ap.parse_args()

    sa, da = parse(args.a)
    sb, db = parse(args.b)

    out = ["# VMMap 快照对比", "",
           "- A: " + BT + args.a + BT,
           "- B: " + BT + args.b + BT,
           "",
           "> 单位是 KB。VMMap 的汇总与自研 memvad 是同一套 VAD 语义, 可以互相印证。",
           ""]

    # ---- 汇总 diff ----
    out += ["## 1. 分类汇总对比", "",
            "| 类型 | A 提交 | B 提交 | 变化 | A 私有 | B 私有 | 变化 |",
            "|---|---:|---:|---:|---:|---:|---:|"]
    keys = list(sa.keys())
    for k in sb.keys():
        if k not in keys:
            keys.append(k)
    grew = []
    for k in keys:
        a = sa.get(k, {"committed": 0, "private": 0})
        b = sb.get(k, {"committed": 0, "private": 0})
        ac = a.get("committed") or 0
        bc = b.get("committed") or 0
        ap_ = a.get("private") or 0
        bp = b.get("private") or 0
        out.append("| %s | %s | %s | %s | %s | %s | %s |" % (
            k, human_kb(ac), human_kb(bc), human_kb(bc - ac),
            human_kb(ap_), human_kb(bp), human_kb(bp - ap_)))
        if bc - ac > 0:
            grew.append((k, bc - ac, bp - ap_))
    out.append("")

    if grew:
        out += ["### 提交量增长的类型", ""]
        for k, dc, dp in sorted(grew, key=lambda x: -x[1]):
            out.append("- **%s**: 提交 %s (私有 %s)" % (k, human_kb(dc), human_kb(dp)))
        out.append("")

    # ---- 按 Details 聚合的明细 ----
    agg_a = aggregate(da)
    agg_b = aggregate(db)
    all_keys = list(agg_a.keys())
    for k in agg_b.keys():
        if k not in all_keys:
            all_keys.append(k)
    rows = []
    for k in all_keys:
        a = agg_a.get(k, {"committed": 0, "private": 0, "count": 0})
        b = agg_b.get(k, {"committed": 0, "private": 0, "count": 0})
        dc = b["committed"] - a["committed"]
        if dc > 0:
            rows.append((k, dc, b["committed"], b["count"]))
    rows.sort(key=lambda x: -x[1])

    out += ["## 2. 按 (类型/保护属性/映射文件) 聚合的增长", ""]
    if rows:
        out += ["| 类型 | 保护 | 映射文件/说明 | 增长提交量 | B 提交总量 | 区域数 |",
                "|---|---|---|---:|---:|---:|"]
        for (t, p, d), dc, bc, cnt in rows[:args.top]:
            out.append("| %s | %s | %s | %s | %s | %d |" % (
                t, p, BT + d.replace("|", "\\|") + BT, human_kb(dc), human_kb(bc), cnt))
    else:
        out.append("(没有增长的聚合项)")
    out.append("")

    # ---- B 里最大的区域 ----
    top_regions = sorted(db, key=lambda d: -(d["committed"] or 0))[:args.top]
    out += ["## 3. B 快照里提交量最大的区域", "",
            "| 地址 | 类型 | 保护 | 提交 | 私有 | 大小 | 映射文件/说明 |",
            "|---|---|---|---:|---:|---:|---|"]
    for d in top_regions:
        out.append("| %s | %s | %s | %s | %s | %s | %s |" % (
            d["addr"], d["type"], d["protection"],
            human_kb(d["committed"]), human_kb(d["private"]), human_kb(d["size"]),
            BT + d["details"].replace("|", "\\|") + BT))
    out.append("")

    # ---- 新增区域 ----
    addrs_a = set(d["addr"].strip() for d in da)
    new_regions = [d for d in db if d["addr"].strip() not in addrs_a]
    new_regions.sort(key=lambda d: -(d["committed"] or 0))
    out += ["## 4. B 里新出现、A 里没有的地址区间 (Top %d)" % args.top, "",
            "| 地址 | 类型 | 保护 | 提交 | 大小 | 映射文件/说明 |",
            "|---|---|---|---:|---:|---|"]
    for d in new_regions[:args.top]:
        out.append("| %s | %s | %s | %s | %s | %s |" % (
            d["addr"], d["type"], d["protection"], human_kb(d["committed"]),
            human_kb(d["size"]), BT + d["details"].replace("|", "\\|") + BT))
    if not new_regions:
        out.append("| (无) | | | | | |")
    out.append("")

    out += ["## 判读", "",
            "* 提交量涨在 **Heap** -> 堆分配, 交给 UMDH / memtrack 看调用栈",
            "* 提交量涨在 **Private Data** 且保护属性是 Read/Write -> 大块 VirtualAlloc,",
            "  用 memvad 的差分找具体地址区间, 再用 symaddr 定位到模块",
            "* **Mapped File** 涨 -> 内存映射文件 (比如大图、字体、shader), 查映射文件名",
            "* **Image** 涨 -> 加载了更多模块, 不是内存泄漏",
            ""]

    text = "\n".join(out)
    if args.md:
        with open(args.md, "w", encoding="utf-8") as fh:
            fh.write(text)
        print("[写出] " + args.md)
    if not args.quiet:
        print(text)


if __name__ == "__main__":
    sys.exit(main())
