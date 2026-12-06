using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Text;

namespace EtlStack
{
    // 离线符号化服务: 复用本工程已验证可用的原生工具 symaddr.exe。
    //
    // 为什么不用 C# 直接 P/Invoke DbgHelp:
    //   实测在本机上, C# 侧 SymFromAddr / SymGetModuleInfo64 一律返回 87
    //   (ERROR_INVALID_PARAMETER), 无论 SizeOfStruct 取 4~20 都一样;
    //   而同一台机器上原生 symaddr.exe 对完全相同的地址能正常解析出
    //   "ntdll!RtlpHpPerHeapStackTraceInitialize" 与文件:行。
    //   与其继续和 P/Invoke 的坑搏斗, 不如直接复用已验证的原生实现。
    //
    // 调用方式: 每个模块一次进程, 批量传入多个 RVA, 解析 symaddr 的输出。
    //   symaddr <module> <rva1> <rva2> ...
    // 输出每行形如:
    //   0x150EF4 -> ntdll!RtlpHpPerHeapStackTraceInitialize  +0x14
    //   0x5000 -> multipage_harness!QArrayDataPointer<QString>::reallocateAndGrow  (qarraydatapointer.h:241)  +0x210
    internal sealed class SymbolService
    {
        private readonly string symaddrPath;
        private readonly string symbolPath;
        private readonly Dictionary<string, Dictionary<ulong, string>> moduleCache = new Dictionary<string, Dictionary<ulong, string>>(StringComparer.OrdinalIgnoreCase);
        private readonly HashSet<string> failedModules = new HashSet<string>(StringComparer.OrdinalIgnoreCase);

        public SymbolService(string symaddrExe, string symbolPath)
        {
            symaddrPath = symaddrExe;
            this.symbolPath = symbolPath;
        }

        public bool Ready { get { return !string.IsNullOrEmpty(symaddrPath) && File.Exists(symaddrPath); } }

        public string LastError = "";

        // moduleFile : 模块在磁盘上的路径
        // rva        : 帧地址在该模块里的相对偏移
        public string Resolve(string moduleFile, ulong rva, bool wantLine)
        {
            if (!Ready) return null;
            if (failedModules.Contains(moduleFile)) return null;

            Dictionary<ulong, string> map;
            if (!moduleCache.TryGetValue(moduleFile, out map))
            {
                map = new Dictionary<ulong, string>();
                moduleCache[moduleFile] = map;
            }

            string sym;
            if (map.TryGetValue(rva, out sym)) return sym;

            // 还没解析过这个 RVA: 调一次 symaddr 把它解析出来 (同一模块的后续 RVA 会复用缓存)
            Preload(moduleFile, new List<ulong> { rva });
            if (!map.TryGetValue(rva, out sym)) return null;
            return sym;
        }

        // 预先批量解析某个模块的一批 RVA (一次进程调用)
        public void Preload(string moduleFile, List<ulong> rvas)
        {
            if (!Ready || rvas == null || rvas.Count == 0) return;
            if (failedModules.Contains(moduleFile)) return;

            Dictionary<ulong, string> map;
            if (!moduleCache.TryGetValue(moduleFile, out map))
            {
                map = new Dictionary<ulong, string>();
                moduleCache[moduleFile] = map;
            }

            var todo = new List<ulong>();
            foreach (ulong r in rvas) if (!map.ContainsKey(r)) todo.Add(r);
            if (todo.Count == 0) return;

            var psi = new ProcessStartInfo();
            psi.FileName = symaddrPath;
            psi.UseShellExecute = false;
            psi.RedirectStandardOutput = true;
            psi.RedirectStandardError = true;
            psi.CreateNoWindow = true;
            psi.StandardOutputEncoding = Encoding.UTF8;

            var sb = new StringBuilder();
            sb.Append(Quote(moduleFile));
            foreach (ulong r in todo) sb.Append(" 0x").Append(r.ToString("X", CultureInfo.InvariantCulture));
            psi.Arguments = sb.ToString();

            if (!string.IsNullOrEmpty(symbolPath))
                psi.EnvironmentVariables["_NT_SYMBOL_PATH"] = symbolPath;

            try
            {
                using (Process proc = Process.Start(psi))
                {
                    string stdout = proc.StandardOutput.ReadToEnd();
                    proc.StandardError.ReadToEnd();
                    proc.WaitForExit();
                    ParseOutput(stdout, map);
                }
            }
            catch (Exception ex)
            {
                LastError = moduleFile + ": " + ex.Message;
                failedModules.Add(moduleFile);
            }
        }

        // 解析 symaddr 的输出:
        //   0x150EF4 -> ntdll!RtlpHpPerHeapStackTraceInitialize  +0x14
        //   0x5000 -> multipage_harness!foo::bar  (file.h:241)  +0x210
        private static void ParseOutput(string stdout, Dictionary<ulong, string> map)
        {
            if (string.IsNullOrEmpty(stdout)) return;
            string[] lines = stdout.Split(new char[] { (char)10, (char)13 }, StringSplitOptions.RemoveEmptyEntries);
            foreach (string raw in lines)
            {
                string line = raw.Trim();
                int arrow = line.IndexOf("->", StringComparison.Ordinal);
                if (arrow <= 0) continue;
                string left = line.Substring(0, arrow).Trim();
                if (!left.StartsWith("0x", StringComparison.OrdinalIgnoreCase)) continue;
                ulong rva;
                if (!ulong.TryParse(left.Substring(2), NumberStyles.HexNumber, CultureInfo.InvariantCulture, out rva))
                    continue;

                string rest = line.Substring(arrow + 2).Trim();
                if (rest.EndsWith("<无符号>", StringComparison.Ordinal)) continue;

                // 取出尾部的 "  +0xNN" 位移 —— 它是判断符号可信度的关键
                ulong disp = 0;
                bool haveDisp = false;
                int plus = rest.LastIndexOf("  +0x", StringComparison.Ordinal);
                if (plus > 0)
                {
                    string dispText = rest.Substring(plus + 5).Trim();
                    rest = rest.Substring(0, plus);
                    ulong parsed;
                    if (ulong.TryParse(dispText, NumberStyles.HexNumber, CultureInfo.InvariantCulture, out parsed))
                    {
                        disp = parsed;
                        haveDisp = true;
                    }
                }
                rest = rest.Trim();
                if (rest.Length == 0) continue;

                // 归一化模块前缀: symaddr 输出可能形如 "ntoskrnl!ntoskrnl!RtlWalkFrameChain"
                // (SymGetModuleInfo64 给的模块名 + DbgHelp 符号里自带的模块前缀), 去掉重复的一层
                int bang = rest.IndexOf('!');
                if (bang > 0)
                {
                    string modPart = rest.Substring(0, bang);
                    string symPart = rest.Substring(bang + 1);
                    while (symPart.StartsWith(modPart + "!", StringComparison.Ordinal))
                        symPart = symPart.Substring(modPart.Length + 1);
                    rest = modPart + "!" + symPart;
                }

                // 可信度判定:
                //   带 文件:行            -> 真符号 (本地 PDB 命中, 最可信)
                //   位移 <= 0x40          -> 真符号 (函数入口附近)
                //   位移很大              -> DbgHelp 回退到"最近的导出符号", 名字是错的,
                //                           只能当模块级线索, 必须显式标注, 不能当事实
                bool exact = rest.IndexOf('(') > 0 || (haveDisp && disp <= 0x40);
                if (!exact)
                {
                    // 近似导出符号的名字是错的 (DbgHelp 只能回退到"最近的导出符号"),
                    // 把它当函数名展示会误导排查方向。降级成模块名 + 位移, 明确表明只知道模块。
                    int mb = rest.IndexOf('!');
                    string modOnly = mb > 0 ? rest.Substring(0, mb) : rest;
                    rest = modOnly + "![?无本地PDB, 仅导出符号, 位移 +0x"
                          + disp.ToString("X", CultureInfo.InvariantCulture) + "]";
                }

                map[rva] = rest;
            }
        }

        private static string Quote(string s)
        {
            return "\"" + s.Replace("\"", "\\\"") + "\"";
        }
    }
}