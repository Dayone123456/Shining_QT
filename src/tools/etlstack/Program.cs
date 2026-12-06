using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Text;
using Microsoft.Diagnostics.Tracing;
using Microsoft.Diagnostics.Tracing.Etlx;
using Microsoft.Diagnostics.Symbols;
using System.Runtime.InteropServices;

namespace EtlStack
{
    internal sealed class Agg
    {
        public long Bytes;
        public long Count;
        public long MaxOne;
        public List<string> Frames = new List<string>();
        public int Pid;
        public string Proc;
    }

    internal static class Program
    {
        private const char BS = (char)92;
        private const char NLF = (char)10;

        private static int Main(string[] args)
        {
            Console.OutputEncoding = Encoding.UTF8;

            string etl = null;
            long minBytes = 65536;
            int top = 30;
            int wantPid = 0;
            string wantProc = null;
            string jsonOut = null;
            string mdOut = null;
            string symbolDir = null;
            bool listOnly = false;
            int maxFrames = 24;

            for (int i = 0; i < args.Length; i++)
            {
                string a = args[i];
                string Next() => (i + 1 < args.Length) ? args[++i] : null;
                switch (a)
                {
                    case "--min-bytes": long.TryParse(Next(), out minBytes); break;
                    case "--top": int.TryParse(Next(), out top); break;
                    case "--pid": int.TryParse(Next(), out wantPid); break;
                    case "--proc": wantProc = Next(); break;
                    case "--json": jsonOut = Next(); break;
                    case "--md": mdOut = Next(); break;
                    case "--symbol-dir": symbolDir = Next(); break;
                    case "--list-events": listOnly = true; break;
                    case "--frames": int.TryParse(Next(), out maxFrames); break;
                    case "--diag": dbgDiag = true; dbgDiagLimit = 400; break;
                    case "--source": wantSource = true; break;
                    default:
                        if (etl == null) etl = a;
                        break;
                }
            }

            if (etl == null)
            {
                Console.Error.WriteLine("用法: etlstack <file.etl> [--min-bytes N] [--top N] [--pid N] [--proc NAME] [--frames N] [--md F] [--json F] [--symbol-dir DIR] [--source] [--list-events]");
                return 64;
            }
            if (!File.Exists(etl)) { Console.Error.WriteLine("找不到文件: " + etl); return 66; }

            if (string.IsNullOrEmpty(symbolDir))
            {
                symbolDir = Environment.GetEnvironmentVariable("_NT_SYMBOL_PATH");
                if (string.IsNullOrEmpty(symbolDir))
                {
                    string repo = FindRepoRoot();
                    if (repo != null)
                    {
                        string cand = Path.Combine(repo, "tools", "symbols");
                        if (Directory.Exists(cand)) symbolDir = cand;
                    }
                }
            }

            Console.WriteLine("== ETL 栈聚合器 (Microsoft.Diagnostics.Tracing.TraceEvent 3.1.21) ==");
            Console.WriteLine("ETL      : " + etl);
            Console.WriteLine("符号目录 : " + (symbolDir ?? "(未设置)"));

            TraceLog etlx = TraceLog.OpenOrConvert(etl, null);
            Console.WriteLine("事件数   : " + etlx.EventCount + "   有调用栈: " + etlx.HasCallStacks);
            Console.WriteLine("");

            SymbolReader reader = null;
            if (!string.IsNullOrEmpty(symbolDir))
            {
                // 用 TextWriter.Null: SymbolReader 会把大量 "FindSymbolFilePath ..." 调试信息写到 writer,
                // 指向 Console.Error 会把工具输出淹没。
                try { reader = new SymbolReader(TextWriter.Null, symbolDir, null); }
                catch (Exception ex) { Console.Error.WriteLine("[!] 符号读取器初始化失败: " + ex.Message); }
            }

            // 符号化: 复用原生 symaddr.exe (已验证可用的 DbgHelp 实现)。
            // TraceEvent 自带的解析器在 .NET 8 上依赖 DIA, 本机 DIA 未注册 COM,
            // 结果所有帧都解析不出方法名; C# 直接 P/Invoke DbgHelp 也实测失败 (err=87)。
            SymbolService symbols = null;
            if (!string.IsNullOrEmpty(symbolDir))
            {
                string symaddrExe = FindSymaddr();
                if (symaddrExe != null)
                {
                    symbols = new SymbolService(symaddrExe, symbolDir);
                    if (!symbols.Ready)
                    {
                        Console.Error.WriteLine("[!] 找不到 symaddr.exe, 只能给出模块名");
                        symbols = null;
                    }
                }
                else
                {
                    Console.Error.WriteLine("[!] 找不到 symaddr.exe, 只能给出模块名 (先跑 scripts\\build.ps1)");
                }
            }

            var eventCounts = new Dictionary<string, int>();
            var agg = new Dictionary<string, Agg>();
            var payloadSample = new Dictionary<string, string>();
            long totalBytes = 0, matchedBytes = 0, totalCount = 0, matchedCount = 0, noStackCount = 0;

            // ---- 第一遍: 收集所有分配事件的 (模块路径, RVA), 批量交给 symaddr 符号化 ----
            // 逐帧调 symaddr 会非常慢 (每个 RVA 一次进程), 收集齐了再按模块批量解析。
            var pendingRvas = new Dictionary<string, List<ulong>>(StringComparer.OrdinalIgnoreCase);
            if (symbols != null && symbols.Ready)
            {
                foreach (TraceEvent e in etlx.Events)
                {
                    if (!LooksLikeAlloc(e.EventName)) continue;
                    long sz = PayloadLong(e, "Size");
                    if (sz <= 0) sz = PayloadLong(e, "Length");
                    if (sz <= 0) sz = PayloadLong(e, "AllocationSize");
                    if (sz <= 0) sz = PayloadLong(e, "SizeInBytes");
                    if (sz <= 0) continue;
                    if (wantPid > 0 && e.ProcessID != wantPid) continue;
                    if (!string.IsNullOrEmpty(wantProc) &&
                        (e.ProcessName ?? "").IndexOf(wantProc, StringComparison.OrdinalIgnoreCase) < 0) continue;
                    if (sz < minBytes) continue;

                    int guard = 0;
                    for (TraceCallStack cs = e.CallStack(); cs != null && guard < 256; cs = cs.Caller)
                    {
                        guard++;
                        TraceCodeAddress ca = cs.CodeAddress;
                        if (ca == null) continue;
                        TraceModuleFile mf = ca.ModuleFile;
                        if (mf == null || string.IsNullOrEmpty(mf.FilePath) || mf.ImageBase == 0) continue;
                        ulong rva = ca.Address - mf.ImageBase;
                        List<ulong> lst;
                        if (!pendingRvas.TryGetValue(mf.FilePath, out lst))
                        {
                            lst = new List<ulong>();
                            pendingRvas[mf.FilePath] = lst;
                        }
                        if (!lst.Contains(rva)) lst.Add(rva);
                    }
                }
                foreach (var kv in pendingRvas) symbols.Preload(kv.Key, kv.Value);
                Console.WriteLine("   符号化: " + pendingRvas.Count + " 个模块, "
                    + pendingRvas.Values.Sum(v => v.Count) + " 个地址");
                Console.WriteLine("");
            }

            foreach (TraceEvent e in etlx.Events)
            {
                string en = e.EventName;
                eventCounts.TryGetValue(en, out int c0); eventCounts[en] = c0 + 1;

                if (!payloadSample.ContainsKey(en))
                {
                    var b = new StringBuilder();
                    string[] names = e.PayloadNames;
                    for (int k = 0; k < names.Length; k++)
                    {
                        object v = e.PayloadValue(k);
                        b.Append(names[k]).Append("=").Append(v == null ? "" : v.ToString()).Append("  ");
                    }
                    payloadSample[en] = b.ToString();
                }

                if (!LooksLikeAlloc(en)) continue;

                // WPR 的 VirtualMem/Alloc 用 "Length" 表示字节数, 经典内核 MemAlloc 用 "Size"
                long size = PayloadLong(e, "Size");
                if (size <= 0) size = PayloadLong(e, "Length");
                if (size <= 0) size = PayloadLong(e, "AllocationSize");
                if (size <= 0) size = PayloadLong(e, "SizeInBytes");
                if (size <= 0) continue;

                int pid = e.ProcessID;
                string pname = e.ProcessName ?? "";
                if (wantPid > 0 && pid != wantPid) continue;
                if (!string.IsNullOrEmpty(wantProc) &&
                    pname.IndexOf(wantProc, StringComparison.OrdinalIgnoreCase) < 0) continue;
                if (size < minBytes) continue;

                totalBytes += size; totalCount++;

                var frames = BuildFrames(e, reader, symbols, maxFrames);
                string key = frames.Count == 0 ? "<无调用栈>" : string.Join(" <- ", frames);

                Agg g;
                if (!agg.TryGetValue(key, out g))
                {
                    g = new Agg { Frames = frames, Pid = pid, Proc = pname };
                    agg[key] = g;
                }
                g.Bytes += size; g.Count++; matchedBytes += size; matchedCount++;
                if (size > g.MaxOne) g.MaxOne = size;
                if (frames.Count == 0) noStackCount++;
            }


            Console.WriteLine("== 事件类型统计 (Top 20) ==");
            foreach (var kv in eventCounts.OrderByDescending(k => k.Value).Take(20))
                Console.WriteLine("   " + kv.Value.ToString().PadLeft(9) + "  " + kv.Key);
            Console.WriteLine("");

            if (listOnly)
            {
                Console.WriteLine("== 各类事件的 payload 样本 ==");
                foreach (var kv in payloadSample)
                {
                    string s = kv.Value;
                    if (s.Length > 200) s = s.Substring(0, 200) + " ...";
                    Console.WriteLine("   " + kv.Key + " => " + s);
                }
                return 0;
            }

            Console.WriteLine("== 分配聚合结果 ==");
            Console.WriteLine("   命中分配: " + totalCount + " 次, 合计 " + human(totalBytes));
            string pct = totalBytes > 0 ? (matchedBytes * 100.0 / totalBytes).ToString("F1") + "%" : "-";
            Console.WriteLine("   能解析出调用栈: " + matchedCount + " 次, " + human(matchedBytes) + " (" + pct + ")");
            if (noStackCount > 0) Console.WriteLine("   其中没有栈的: " + noStackCount + " 次");
            Console.WriteLine("");

            var ordered = agg.OrderByDescending(k => k.Value.Bytes).ToList();
            var sb = new StringBuilder();
            sb.Append("| # | 分配点调用栈 (最内层 -> 最外层) | 分配总量 | 次数 | 单次最大 | 进程 |");
            sb.Append(NLF).Append("|---:|---|---:|---:|---:|---|");
            int rank = 0;
            foreach (var kv in ordered.Take(top))
            {
                rank++;
                string name = RenderStack(kv.Value.Frames);
                sb.Append(NLF).Append("| ").Append(rank).Append(" | ").Append(name).Append(" | ")
                  .Append(human(kv.Value.Bytes)).Append(" | ").Append(kv.Value.Count)
                  .Append(" | ").Append(human(kv.Value.MaxOne)).Append(" | ")
                  .Append(kv.Value.Proc).Append("(").Append(kv.Value.Pid).Append(") |");
            }
            if (ordered.Count == 0) sb.Append(NLF).Append("| | (没有匹配到分配事件) | 0 B | 0 | 0 B | |");
            string table = sb.ToString();

            Console.WriteLine(table);
            Console.WriteLine("");
            if (agg.Count > top)
                Console.WriteLine("   (共 " + agg.Count + " 个分配点, 这里只显示前 " + top + " 个)");

            Console.WriteLine("== Top 分配点的逐帧明细 (最内层在前) ==");
            foreach (var kv in ordered.Take(Math.Min(top, 5)))
            {
                Console.WriteLine("");
                Console.WriteLine("   [" + human(kv.Value.Bytes) + " / " + kv.Value.Count + " 次 / " + kv.Value.Proc + "]");
                if (kv.Value.Frames.Count == 0) { Console.WriteLine("      <无调用栈>"); continue; }
                for (int fi = 0; fi < kv.Value.Frames.Count; fi++)
                    Console.WriteLine("      " + fi.ToString().PadLeft(2) + ". " + kv.Value.Frames[fi]);
            }

            var md = new StringBuilder();
            md.Append("# ETL 分配栈聚合").Append(NLF).Append(NLF);
            md.Append("- ETL: ").Append(etl).Append(NLF);
            md.Append("- 命中分配: ").Append(totalCount).Append(" 次 / ").Append(human(totalBytes)).Append(NLF);
            md.Append("- 能解析出调用栈: ").Append(matchedCount).Append(" 次 / ").Append(human(matchedBytes)).Append(NLF);
            md.Append("- 符号目录: ").Append(symbolDir ?? "(未设置)").Append(NLF).Append(NLF);
            md.Append("## 按分配总量排序").Append(NLF).Append(NLF).Append(table).Append(NLF);

            if (mdOut != null) { File.WriteAllText(mdOut, md.ToString(), new UTF8Encoding(true)); Console.WriteLine("[写出] " + mdOut); }
            if (jsonOut != null)
            {
                var arr = new List<Dictionary<string, object>>();
                foreach (var kv in ordered)
                    arr.Add(new Dictionary<string, object> {
                        { "stack", kv.Value.Frames }, { "bytes", kv.Value.Bytes },
                        { "count", kv.Value.Count }, { "max", kv.Value.MaxOne },
                        { "pid", kv.Value.Pid }, { "process", kv.Value.Proc } });
                var payload = new Dictionary<string, object>();
                payload["total_bytes"] = totalBytes;
                payload["total_count"] = totalCount;
                payload["matched_bytes"] = matchedBytes;
                payload["matched_count"] = matchedCount;
                payload["sites"] = arr;
                File.WriteAllText(jsonOut, Json.Write(payload), new UTF8Encoding(true));
                Console.WriteLine("[写出] " + jsonOut);
            }
            return 0;
        }

        // 找 symaddr.exe: 先看 build\bin, 再看 PATH
        private static string FindSymaddr()
        {
            string repo = FindRepoRoot();
            if (repo != null)
            {
                string candidate = Path.Combine(repo, "build", "bin", "symaddr.exe");
                if (File.Exists(candidate)) return candidate;
            }
            string pathVar = Environment.GetEnvironmentVariable("PATH") ?? "";
            foreach (string dir in pathVar.Split(Path.PathSeparator))
            {
                if (string.IsNullOrEmpty(dir)) continue;
                string candidate = Path.Combine(dir.Trim(), "symaddr.exe");
                if (File.Exists(candidate)) return candidate;
            }
            return null;
        }
        private static string FindRepoRoot()
        {
            var dir = new DirectoryInfo(AppContext.BaseDirectory);
            while (dir != null)
            {
                if (Directory.Exists(Path.Combine(dir.FullName, "scripts")) &&
                    Directory.Exists(Path.Combine(dir.FullName, "tools")))
                    return dir.FullName;
                dir = dir.Parent;
            }
            return null;
        }

        private static bool LooksLikeAlloc(string eventName)
        {
            // WPR 的 VirtualAllocation profile 抓到的事件名是 "VirtualMem/Alloc" / "VirtualMem/Free";
            // 经典内核 provider 的是 "MemAlloc"; 两者都要认。
            if (eventName.EndsWith("/Alloc", StringComparison.OrdinalIgnoreCase)) return true;
            if (eventName.IndexOf("MemAlloc", StringComparison.OrdinalIgnoreCase) >= 0) return true;
            if (eventName.IndexOf("VirtualAlloc", StringComparison.OrdinalIgnoreCase) >= 0) return true;
            if (eventName.IndexOf("HeapAlloc", StringComparison.OrdinalIgnoreCase) >= 0) return true;
            return false;
        }

        private static long PayloadLong(TraceEvent e, string name)
        {
            string[] names = e.PayloadNames;
            for (int i = 0; i < names.Length; i++)
            {
                if (!string.Equals(names[i], name, StringComparison.OrdinalIgnoreCase)) continue;
                object v = e.PayloadValue(i);
                if (v == null) continue;
                try
                {
                    if (v is long l) return l;
                    if (v is int i2) return i2;
                    if (v is uint u) return u;
                    if (v is ulong ul) return (long)ul;
                    if (v is IntPtr ip) return ip.ToInt64();
                    if (v is UIntPtr up) return (long)up.ToUInt64();
                    string s = v.ToString();
                    if (string.IsNullOrEmpty(s)) continue;
                    s = s.Trim();
                    if (s.StartsWith("0x", StringComparison.OrdinalIgnoreCase))
                        return Convert.ToInt64(s.Substring(2), 16);
                    long parsed;
                    if (long.TryParse(s, NumberStyles.Integer, CultureInfo.InvariantCulture, out parsed))
                        return parsed;
                    ulong up2;
                    if (ulong.TryParse(s, NumberStyles.Integer, CultureInfo.InvariantCulture, out up2))
                        return (long)up2;
                }
                catch { }
            }
            return 0;
        }

        private static bool wantSource = false;
        private static bool dbgDiag = false;
        private static int dbgDiagLimit = 0;
        private static int diagShown = 0;

        private static List<string> BuildFrames(TraceEvent e, SymbolReader reader, SymbolService symbols, int maxFrames)
        {
            var result = new List<string>();
            try
            {
                int guard = 0;
                string lastModule = null;
                int lastNoSym = 0;
                for (TraceCallStack cs = e.CallStack(); cs != null && guard < 256; cs = cs.Caller)
                {
                    guard++;
                    TraceCodeAddress ca = cs.CodeAddress;
                    if (ca == null) continue;
                    string module = ca.ModuleName ?? "?";
                    string method = ca.FullMethodName ?? "";
                    if (method.StartsWith(module + "!", StringComparison.Ordinal))
                        method = method.Substring(module.Length + 1);
                    string extra = "";
                    bool hasModulePrefix = false;

                    // 符号化: 需要模块文件路径 + 帧在该模块里的 RVA
                    if (symbols != null)
                    {
                        try
                        {
                            TraceModuleFile mf = ca.ModuleFile;
                            string diagSym = null;
                            if (mf != null && !string.IsNullOrEmpty(mf.FilePath) && mf.ImageBase != 0)
                            {
                                // ETL 里的地址属于被跟踪进程的地址空间, 换算成 RVA
                                ulong etlBase = mf.ImageBase;
                                ulong etlAddr = ca.Address;
                                ulong rva = etlAddr - etlBase;
                                diagSym = symbols == null ? null : symbols.Resolve(mf.FilePath, rva, wantSource);
                            }
                            if (dbgDiag && diagShown < dbgDiagLimit)
                            {
                                diagShown++;
                                Console.Error.WriteLine("[diag] mod=" + module
                                    + " file=" + (mf == null ? "<null mf>" : mf.FilePath)
                                    + " imgBase=0x" + (mf == null ? 0UL : mf.ImageBase).ToString("X")
                                    + " addr=0x" + ca.Address.ToString("X")
                                    + " pdb=" + (mf == null ? "" : mf.PdbName)
                                    + " sym=" + (diagSym ?? "<null>"));
                            }
                            if (!string.IsNullOrEmpty(diagSym))
                            {
                                // diagSym 已经是 "模块!符号" 或 "模块!符号  (文件:行)" 的完整形态,
                                // 不能再往前面拼模块名, 否则会出现 "ntoskrnl!ntoskrnl!xxx" 这种重复。
                                int sp = diagSym.IndexOf("  (", StringComparison.Ordinal);
                                if (sp > 0)
                                {
                                    method = diagSym.Substring(0, sp);
                                    extra = " " + diagSym.Substring(sp + 1);
                                }
                                else
                                {
                                    method = diagSym;
                                }
                                hasModulePrefix = true;
                            }
                        }
                        catch { }
                    }

                    if (method.Length == 0 && extra.Length == 0 && reader != null && wantSource)
                    {
                        try
                        {
                            SourceLocation loc = ca.GetSourceLine(reader);
                            if (loc != null && loc.LineNumber > 0)
                            {
                                string path = null;
                                try { path = loc.SourceFile.GetSourceFile(false); } catch { }
                                if (!string.IsNullOrEmpty(path))
                                    extra = " (" + Path.GetFileName(path) + ":" + loc.LineNumber + ")";
                            }
                        }
                        catch { }
                    }
                    if (method.Length == 0 && extra.Length == 0)
                    {
                        // 系统模块没有本地 PDB 时只剩模块名, 连续同模块的帧折叠成 "x N", 否则表格会被刷屏
                        if (module == lastModule) { lastNoSym++; continue; }
                        FlushNoSym(result, ref lastModule, ref lastNoSym);
                        lastModule = module; lastNoSym = 1;
                        result.Add(module + "!<no symbol>");
                    }
                    else
                    {
                        FlushNoSym(result, ref lastModule, ref lastNoSym);
                        result.Add(hasModulePrefix ? method + extra : module + "!" + method + extra);
                    }
                }
                FlushNoSym(result, ref lastModule, ref lastNoSym);
                if (maxFrames > 0 && result.Count > maxFrames)
                {
                    int total = result.Count;
                    result = result.GetRange(0, maxFrames);
                    result.Add("... (栈深截断, 原始 " + total + " 帧)");
                }
            }
            catch { }
            return result;
        }

        private static void FlushNoSym(List<string> result, ref string lastModule, ref int lastNoSym)
        {
            if (lastNoSym > 1 && result.Count > 0)
                result[result.Count - 1] = result[result.Count - 1] + " x" + lastNoSym;
            lastModule = null; lastNoSym = 0;
        }

        private static string RenderStack(List<string> frames)
        {
            if (frames == null || frames.Count == 0) return "<无调用栈>";
            // 表格单元格里用 <br> 换行, 头尾各留几帧, 中间折叠, 保证既有代表性又不刷屏
            const int HEAD = 6, TAIL = 3;
            var parts = new List<string>();
            if (frames.Count <= HEAD + TAIL + 1)
            {
                parts.AddRange(frames);
            }
            else
            {
                for (int i = 0; i < HEAD; i++) parts.Add(frames[i]);
                parts.Add("... 省略 " + (frames.Count - HEAD - TAIL) + " 帧 ...");
                for (int i = frames.Count - TAIL; i < frames.Count; i++) parts.Add(frames[i]);
            }
            var sb = new StringBuilder();
            for (int i = 0; i < parts.Count; i++)
            {
                if (i > 0) sb.Append("<br>");
                sb.Append(parts[i].Replace("|", BS + "|"));
            }
            return sb.ToString();
        }

        private static string human(long n)
        {
            double v = n;
            if (Math.Abs(v) >= 1L << 30) return (v / (1L << 30)).ToString("F2") + " GB";
            if (Math.Abs(v) >= 1L << 20) return (v / (1L << 20)).ToString("F2") + " MB";
            if (Math.Abs(v) >= 1L << 10) return (v / (1L << 10)).ToString("F2") + " KB";
            return n + " B";
        }
    }

    internal static class Json
    {
        private const char BS = (char)92;

        public static string Write(object o)
        {
            var sb = new StringBuilder();
            WriteValue(sb, o);
            return sb.ToString();
        }

        private static void WriteValue(StringBuilder sb, object o)
        {
            if (o == null) { sb.Append("null"); return; }
            if (o is string s) { sb.Append('"').Append(Esc(s)).Append('"'); return; }
            if (o is bool b) { sb.Append(b ? "true" : "false"); return; }
            if (o is long l) { sb.Append(l.ToString(CultureInfo.InvariantCulture)); return; }
            if (o is int i2) { sb.Append(i2.ToString(CultureInfo.InvariantCulture)); return; }
            if (o is Dictionary<string, object> dict)
            {
                sb.Append('{');
                bool first = true;
                foreach (var kv in dict)
                {
                    if (!first) sb.Append(',');
                    first = false;
                    sb.Append('"').Append(Esc(kv.Key)).Append('"').Append(':');
                    WriteValue(sb, kv.Value);
                }
                sb.Append('}');
                return;
            }
            if (o is List<Dictionary<string, object>> list)
            {
                sb.Append('[');
                for (int i = 0; i < list.Count; i++)
                {
                    if (i > 0) sb.Append(',');
                    WriteValue(sb, list[i]);
                }
                sb.Append(']');
                return;
            }
            if (o is List<string> sl)
            {
                sb.Append('[');
                for (int i = 0; i < sl.Count; i++)
                {
                    if (i > 0) sb.Append(',');
                    sb.Append('"').Append(Esc(sl[i])).Append('"');
                }
                sb.Append(']');
                return;
            }
            sb.Append(Convert.ToString(o, CultureInfo.InvariantCulture));
        }

        private static string Esc(string s)
        {
            var sb = new StringBuilder();
            foreach (char c in s)
            {
                if (c == '"') sb.Append(BS).Append('"');
                else if (c == BS) sb.Append(BS).Append(BS);
                else if (c == (char)10) sb.Append(BS).Append('n');
                else if (c == (char)13) sb.Append(BS).Append('r');
                else if (c == (char)9) sb.Append(BS).Append('t');
                else sb.Append(c);
            }
            return sb.ToString();
        }
    }
}
