# -*- coding: utf-8 -*-
"""umdh_stack_diff.py —— UMDH 堆快照文本报告的"按调用栈聚合 + 两次快照 diff"

UMDH 的 .ump 是二进制, 必须先转成文本:
    umdh.exe -f snapshot.ump -o snapshot.txt
本脚本解析 UMDH 文本报告, 把分配按"分配点调用栈"聚合, 并比较两次快照的差异。

解析策略 (容错, 因为 UMDH 文本格式随 Windows 版本有差异):

  新版 —— 真实 UMDH 文本输出 (本机 umdh.exe 实测, Win11 26300):
      分配行:  <请求字节数> bytes + <管理开销> at <地址> by BackTraceN
                三个数都是十六进制且没有 0x 前缀, 单位是字节
                (所以 "1000" == 0x1000 == 4096 字节, 不是 1000 字节)
      堆分段:  *- - - - - - - - - - - Heap <基址> <堆名> - - - - - - - - - - -
      栈块:    以 "// BackTraceN" 开头的注释块, 其后是帧行, 例如
                  //     00007FF657283000  ucrtbase!malloc_base (ucrtbase.pdb)
                帧行也可能写成 "0x00007FF657283000  module!symbol"
      栈块缺失时 (例如 UST 栈库满, UMDH 根本没 dump 出栈), 分配会优雅退化到
      "<未能匹配调用栈>" 一类, 而不是崩溃或静默丢数据, 总量仍然正确。

  旧版 —— 本工程原先支持的格式:
      表头列位 (Address/Size) 或行内 Size= 标记, 栈块是
      "Stack trace for allocation at 0xADDR:" 加其后的帧行, 按地址回溯。

  第一遍: 收集栈块 (新版按 BackTraceID, 旧版按分配地址)。
  第二遍: 解析分配行, 新旧两套规则都试, 谁先命中用谁。

  匹配不上调用栈的分配行不会被丢掉, 会汇总进 "<未能匹配调用栈>",
  这样"总量"始终是对的, 不会因为格式变动给出错误的结论。

用法:
    python scripts/tools/umdh_stack_diff.py A.txt B.txt --md out.md
    python scripts/tools/umdh_stack_diff.py A.txt --md out.md
    python scripts/tools/umdh_stack_diff.py A.txt B.txt --top 40 --json out.json
"""

import argparse
import json
import re
import sys
from collections import OrderedDict

BT = chr(96)   # markdown 行内代码的反引号

UNMATCHED = "<未能匹配调用栈>"

ADDR_RE = re.compile(r"(0x[0-9a-fA-F]{8,16})")
FRAME_RE = re.compile(r"^(0x[0-9a-fA-F]{8,16})\s+(.+)$")
SIZE_INLINE_RE = re.compile(r"[Ss]ize\s*[:=]\s*(0x[0-9a-fA-F]+|\d+)")
COL_SPLIT_RE = re.compile(r"\s{2,}")

# ---- 新版 (真实 UMDH 文本输出) ----
# "3C bytes + 34 at 2D040940770 by BackTrace0"
NEW_ALLOC_RE = re.compile(
    r"^(?:0x)?([0-9a-fA-F]+)\s+bytes\s*\+\s*(?:0x)?([0-9a-fA-F]+)\s+"
    r"at\s+(?:0x)?([0-9a-fA-F]+)\s+by\s+BackTrace\s*(\d+)\s*$",
    re.IGNORECASE)
# "// BackTrace0"
NEW_BT_HEADER_RE = re.compile(r"^(?://\s*)?BackTrace\s*(\d+)\s*$", re.IGNORECASE)
# "00007FF657283000  ucrtbase!malloc_base (ucrtbase.pdb)"
NEW_FRAME_RE = re.compile(r"^(?:0x)?([0-9a-fA-F]{8,16})\s+(.+)$")
NEW_HEAP_RE = re.compile(r"\bHeap\s+([0-9a-fA-F]+)\s+([A-Za-z0-9_]+)", re.IGNORECASE)
PDB_SUFFIX_RE = re.compile(r"\s*\([^()]*\)\s*$")
ADDR_ONLY_RE = re.compile(r"^(?:0x)?[0-9a-fA-F]{8,16}$")


def parse_int(text):
    text = text.strip()
    try:
        if text.lower().startswith("0x"):
            return int(text, 16)
        return int(text)
    except ValueError:
        return None


def human(n):
    if n >= 1 << 30:
        return "%.2f GB" % (n / float(1 << 30))
    if n >= 1 << 20:
        return "%.2f MB" % (n / float(1 << 20))
    if n >= 1 << 10:
        return "%.2f KB" % (n / float(1 << 10))
    return "%d B" % n


def is_stack_header(stripped):
    """旧格式的栈块表头: 一行里同时出现 stack 与 0x 地址"""
    low = stripped.lower()
    if "stack" not in low:
        return False
    return bool(ADDR_RE.search(stripped))


def frame_of(stripped):
    """识别旧格式栈帧行, 返回 (地址, 符号) 或 None"""
    m = FRAME_RE.match(stripped)
    if not m:
        return None
    rest = m.group(2).strip()
    if not rest:
        return None
    if "!" in rest[:100] or rest.startswith("("):
        return (m.group(1), rest.split("(")[0].strip())
    return None


def new_frame_of(stripped):
    """识别新版栈帧行 (在 "//" 注释块里), 返回 (地址, 符号) 或 None"""
    if not stripped.startswith("//"):
        return None
    rest = stripped[2:].strip()
    m = NEW_FRAME_RE.match(rest)
    if not m:
        return None
    sym = PDB_SUFFIX_RE.sub("", m.group(2).strip()).strip()
    if not sym:
        return None
    # 帧行必须是 module!symbol 或者一个裸地址, 否则多半是模块表之类的噪声行
    if "!" not in sym and not ADDR_ONLY_RE.match(sym):
        return None
    return (m.group(1), sym)


def heap_of(stripped):
    """识别堆分段标记行, 返回 (基址, 堆名) 或 None"""
    if not stripped.startswith("*- - -"):
        return None
    m = NEW_HEAP_RE.search(stripped)
    if not m:
        return None
    return (m.group(1), m.group(2))


def parse_header_columns(lines):
    """找形如 'Type:  Process ID:  ...  Address:  ...  Size:  ...' 的表头行"""
    for raw in lines:
        cols = [c.strip() for c in COL_SPLIT_RE.split(raw.strip()) if c.strip()]
        if len(cols) >= 2:
            names = [c.rstrip(":").strip().lower() for c in cols]
            if "size" in names and any(n.startswith("address") or n == "addr" for n in names):
                addr_idx = next(i for i, n in enumerate(names)
                                if n.startswith("address") or n == "addr")
                size_idx = names.index("size")
                return addr_idx, size_idx
    return None


def collect_stack_blocks(lines):
    """第一遍: 收集栈块

    返回 (new_blocks, old_blocks):
      new_blocks: {BackTraceID: {"frames": [...], "key": "..."}}
      old_blocks: [{"addr": "0x..." 或 None, "frames": [...], "key": "..."}]
    """
    new_blocks = OrderedDict()
    old_blocks = []
    i = 0
    n = len(lines)
    while i < n:
        line = lines[i]

        mb = NEW_BT_HEADER_RE.match(line)
        if mb:
            bid = int(mb.group(1))
            frames = []
            j = i + 1
            while j < n:
                f = new_frame_of(lines[j])
                if f is None:
                    break
                frames.append(f[1])
                j += 1
            new_blocks[bid] = {"frames": frames,
                               "key": " <- ".join(frames) if frames else ""}
            i = j
            continue

        if is_stack_header(line):
            maddr = ADDR_RE.search(line)
            frames = []
            j = i + 1
            while j < n:
                f = frame_of(lines[j])
                if f is None:
                    break
                frames.append(f[1])
                j += 1
            key = " <- ".join(frames) if frames else "(空栈)"
            old_blocks.append({"addr": maddr.group(1).lower() if maddr else None,
                               "frames": frames, "key": key})
            i = j
            continue

        i += 1
    return new_blocks, old_blocks


def add_stack(stacks, key, size, overhead, frames):
    entry = stacks.get(key)
    if entry is None:
        entry = {"bytes": 0, "count": 0, "overhead": 0,
                 "has_stack": True, "frames": list(frames)}
        stacks[key] = entry
    entry["bytes"] += size
    entry["count"] += 1
    entry["overhead"] += overhead


class Snapshot(object):
    """一份 UMDH 文本报告的解析结果"""

    def __init__(self):
        self.stacks = OrderedDict()
        self.total = 0
        self.matched = 0
        self.unmatched_bytes = 0
        self.unmatched_count = 0
        self.new_rows = 0
        self.old_rows = 0
        self.stack_blocks = 0
        self.heap_names = OrderedDict()
        self.heap_segments = 0
        self.cols = None

    @property
    def format_name(self):
        if self.new_rows and self.old_rows:
            return "两者都有"
        if self.new_rows:
            return "新版"
        if self.old_rows:
            return "旧版"
        return "未识别"

    def detail(self):
        parts = []
        if self.new_rows:
            parts.append("新版分配行 %d 条" % self.new_rows)
        if self.old_rows:
            parts.append("旧版分配行 %d 条" % self.old_rows)
        if not parts:
            parts.append("没有识别到任何分配行")
        parts.append("栈块 %d 个" % self.stack_blocks)
        if self.heap_names:
            parts.append("堆分段 %d 个 (%s)" % (
                self.heap_segments, ", ".join(self.heap_names.keys())))
        return ", ".join(parts)


def parse_umdh(path):
    with open(path, "r", encoding="utf-8-sig", errors="replace") as fh:
        raw_lines = fh.read().splitlines()

    lines = [l.strip() for l in raw_lines]
    snap = Snapshot()
    snap.cols = parse_header_columns(lines)

    new_blocks, old_blocks = collect_stack_blocks(lines)
    snap.stack_blocks = len(new_blocks) + len(old_blocks)

    stack_by_addr = {}
    addrless_keys = []
    frames_by_key = {}
    for blk in new_blocks.values():
        if blk["key"]:
            frames_by_key.setdefault(blk["key"], blk["frames"])
    for blk in old_blocks:
        frames_by_key.setdefault(blk["key"], blk["frames"])
        if blk["addr"]:
            stack_by_addr[blk["addr"]] = blk["key"]
        else:
            addrless_keys.append(blk["key"])

    stacks = snap.stacks
    unmatched = {"bytes": 0, "count": 0, "overhead": 0,
                 "has_stack": False, "frames": []}
    addrless_cursor = 0

    # ---------- 第二遍: 分配行 ----------
    for line in lines:
        if not line:
            continue

        heap = heap_of(line)
        if heap:
            snap.heap_names[heap[1]] = True
            snap.heap_segments += 1
            continue

        # ---- 新版: "N bytes + N at N by BackTraceN" ----
        m = NEW_ALLOC_RE.match(line)
        if m:
            size = int(m.group(1), 16)
            overhead = int(m.group(2), 16)
            bid = int(m.group(4))
            snap.new_rows += 1
            if size <= 0:
                continue
            blk = new_blocks.get(bid)
            if blk and blk["key"]:
                add_stack(stacks, blk["key"], size, overhead, blk["frames"])
            else:
                # 栈块缺失 (UMDH 没 dump 出栈): 退化成"未匹配到调用栈", 不丢数据
                unmatched["bytes"] += size
                unmatched["count"] += 1
                unmatched["overhead"] += overhead
            continue

        # 栈块表头/帧行本身不是分配行
        if NEW_BT_HEADER_RE.match(line) or is_stack_header(line):
            continue
        if new_frame_of(line) or frame_of(line):
            continue

        # ---- 旧版: 表头列位 或 行内 Size= ----
        addr = None
        size = None
        if snap.cols:
            parts = [p for p in COL_SPLIT_RE.split(line) if p.strip()]
            if len(parts) > max(snap.cols):
                a = parse_int(parts[snap.cols[0]])
                s = parse_int(parts[snap.cols[1]])
                if a is not None and s is not None:
                    addr, size = a, s
        if size is None:
            ms = SIZE_INLINE_RE.search(line)
            if ms:
                size = parse_int(ms.group(1))
                ma = ADDR_RE.search(line)
                if ma:
                    addr = parse_int(ma.group(1))
        if size is None or size <= 0:
            continue
        snap.old_rows += 1

        key = None
        if addr is not None:
            key = stack_by_addr.get(hex(addr).lower())
            if key is None:
                key = stack_by_addr.get(("0x%016x" % addr).lower())
        if key is None and addrless_keys:
            # 栈块表头里没有地址时, 按出现顺序配对
            if addrless_cursor < len(addrless_keys):
                key = addrless_keys[addrless_cursor]
                addrless_cursor += 1
        if key is None:
            unmatched["bytes"] += size
            unmatched["count"] += 1
        else:
            add_stack(stacks, key, size, 0, frames_by_key.get(key, []))

    if unmatched["bytes"] > 0:
        stacks[UNMATCHED] = unmatched

    snap.total = sum(v["bytes"] for v in stacks.values())
    snap.matched = snap.total - unmatched["bytes"]
    snap.unmatched_bytes = unmatched["bytes"]
    snap.unmatched_count = unmatched["count"]
    return snap


def render(stacks, top, title, use_delta=False):
    lines = ["", "### " + title, "",
             "| 分配点调用栈 | " + ("增长量" if use_delta else "分配总量") + " | 次数 |",
             "|---|---:|---:|"]
    items = sorted(stacks.items(),
                   key=lambda kv: kv[1].get("delta", kv[1]["bytes"]),
                   reverse=True)[:top]
    for key, v in items:
        amount = v.get("delta", v["bytes"])
        count = v.get("delta_count", v["count"])
        lines.append("| " + BT + key.replace("|", "\\|") + BT +
                     " | " + human(amount) + " | " + str(count) + " |")
    if not items:
        lines.append("| (无记录) | 0 B | 0 |")
    lines.append("")
    return "\n".join(lines)


def summary_line(snap):
    return ("解析出 %d 个分配点, 分配总量 %s, 其中 %s 能匹配到调用栈, "
            "%s 未匹配到调用栈 (%d 个分配点)" % (
                len(snap.stacks), human(snap.total), human(snap.matched),
                human(snap.unmatched_bytes), snap.unmatched_count))


def main():
    ap = argparse.ArgumentParser(description="UMDH 快照按调用栈聚合与 diff")
    ap.add_argument("a", help="第一份 UMDH 文本报告")
    ap.add_argument("b", nargs="?", default="", help="第二份 UMDH 文本报告 (做 diff 时给)")
    ap.add_argument("--top", type=int, default=30, help="表格里显示多少条 (默认 30)")
    ap.add_argument("--md", default="", help="输出 markdown 文件")
    ap.add_argument("--json", default="", help="输出 json 文件")
    ap.add_argument("--quiet", action="store_true", help="不打印到控制台")
    args = ap.parse_args()

    a = parse_umdh(args.a)
    b = parse_umdh(args.b) if args.b else None

    fmt_bits = ["A=%s (%s)" % (a.format_name, a.detail())]
    if b is not None:
        fmt_bits.append("B=%s (%s)" % (b.format_name, b.detail()))
    fmt_line = "[格式] " + " | ".join(fmt_bits)
    print(fmt_line)

    out = ["# UMDH 堆快照分析", "",
           "- A: " + BT + args.a + BT]
    if args.b:
        out.append("- B: " + BT + args.b + BT)
    out += ["",
            "A: " + summary_line(a),
            "",
            "> 识别到的格式: " + " | ".join(fmt_bits),
            "> 表头列位: " + (str(a.cols) if a.cols else "未识别 (改用内联 Size= 解析)") +
            ("" if a.cols else " —— 如果总量明显不对, 说明这个版本的 UMDH 文本格式与预期不同, 请看原始文件核对"),
            ""]
    out.append(render(a.stacks, args.top, "A 快照: 按分配量排序"))

    diff_data = None
    if b is not None:
        out.append("- B: " + summary_line(b))
        out += ["", "**净增 " + human(b.total - a.total) + "**", ""]

        grew = OrderedDict()
        for key, v in b.stacks.items():
            old = a.stacks.get(key, {"bytes": 0, "count": 0})
            delta = v["bytes"] - old["bytes"]
            if delta > 0:
                grew[key] = {"bytes": v["bytes"], "count": v["count"],
                             "delta": delta, "delta_count": v["count"] - old["count"],
                             "has_stack": v.get("has_stack", True)}
        out.append(render(grew, args.top, "两次快照之间增长的分配点", use_delta=True))

        shrunk = OrderedDict()
        for key, v in a.stacks.items():
            new = b.stacks.get(key, {"bytes": 0, "count": 0})
            delta = new["bytes"] - v["bytes"]
            if delta < 0:
                shrunk[key] = {"bytes": v["bytes"], "count": v["count"],
                               "delta": delta, "delta_count": v["count"] - new["count"],
                               "has_stack": v.get("has_stack", True)}
        if shrunk:
            out.append(render(shrunk, args.top, "两次快照之间减少的分配点", use_delta=True))

        diff_data = {"a_total": a.total, "b_total": b.total,
                     "a_matched": a.matched, "b_matched": b.matched,
                     "a_unmatched": a.unmatched_bytes, "b_unmatched": b.unmatched_bytes,
                     "grew": grew, "shrunk": shrunk}

    text = "\n".join(out)
    if args.md:
        with open(args.md, "w", encoding="utf-8") as fh:
            fh.write(text)
        print("[写出] " + args.md)
    if args.json:
        payload = {"a": dict(a.stacks), "b": dict(b.stacks) if b else None,
                   "diff": diff_data}
        with open(args.json, "w", encoding="utf-8") as fh:
            json.dump(payload, fh, ensure_ascii=False, indent=2)
        print("[写出] " + args.json)
    if not args.quiet:
        print(text)


if __name__ == "__main__":
    sys.exit(main())
