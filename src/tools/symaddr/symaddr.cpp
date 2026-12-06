// symaddr —— 把可执行文件里的地址/偏移翻译成 "函数名 (文件:行)"
//
// 用途:
//   * 崩溃现场只拿到 "模块+0x偏移" 时, 用它还原到源码行
//   * memvad 的地址差分结果里, 想把某个地址翻译成模块内的函数
//
// 用法:
//   symaddr <exe|dll> <rva|address> [...]
//   symaddr --base <exe>          只打印加载基址
#include <windows.h>
#include <dbghelp.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#pragma comment(lib, "dbghelp.lib")

namespace {

std::string narrow(const std::wstring &w)
{
    if (w.empty())
        return std::string();
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (n <= 0)
        return std::string();
    std::string out(static_cast<size_t>(n - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, out.data(), n, nullptr, nullptr);
    return out;
}

} // namespace

int main(int argc, char **argv)
{
    SetConsoleOutputCP(CP_UTF8);
    if (argc < 2) {
        std::printf("用法: symaddr <exe|dll> <rva|address> [...]\n");
        return 2;
    }
    const std::string modulePath = argv[1];

    SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES
                  | SYMOPT_FAIL_CRITICAL_ERRORS);
    if (!SymInitialize(GetCurrentProcess(), nullptr, TRUE)) {
        std::printf("SymInitialize 失败 (错误 %lu)\n", GetLastError());
    }
    // 把模块注册进符号处理器, 这样 base+RVA 才有对应的符号
    const DWORD64 loaded = SymLoadModuleEx(GetCurrentProcess(), nullptr, modulePath.c_str(),
                                           nullptr, 0, 0, nullptr, 0);
    const uint64_t base = loaded ? static_cast<uint64_t>(loaded) : 0;

    if (argc == 2) {
        std::printf("加载基址: 0x%llX\n", static_cast<unsigned long long>(base));
        return 0;
    }

    for (int i = 2; i < argc; ++i) {
        const uint64_t input = strtoull(argv[i], nullptr, 0);
        // 输入看起来像绝对地址 (落在模块范围内) 就直接用, 否则当作 RVA
        const uint64_t address = (base && input >= base && input < base + 0x10000000)
                                     ? input
                                     : base + input;

        char nameBuf[sizeof(SYMBOL_INFO) + 512];
        ZeroMemory(nameBuf, sizeof(nameBuf));
        SYMBOL_INFO *sym = reinterpret_cast<SYMBOL_INFO *>(nameBuf);
        sym->SizeOfStruct = sizeof(SYMBOL_INFO);
        sym->MaxNameLen = 512;
        DWORD64 displacement = 0;

        char moduleName[256] = "?";
        IMAGEHLP_MODULE64 mod;
        ZeroMemory(&mod, sizeof(mod));
        mod.SizeOfStruct = sizeof(mod);
        if (SymGetModuleInfo64(GetCurrentProcess(), address, &mod))
            strncpy_s(moduleName, sizeof(moduleName), mod.ModuleName, _TRUNCATE);

        if (SymFromAddr(GetCurrentProcess(), address, &displacement, sym)) {
            IMAGEHLP_LINE64 line;
            ZeroMemory(&line, sizeof(line));
            line.SizeOfStruct = sizeof(line);
            DWORD lineDisp = 0;
            if (SymGetLineFromAddr64(GetCurrentProcess(), address, &lineDisp, &line)) {
                std::printf("%s -> %s!%s  (%s:%u)  +0x%llX\n", argv[i],
                            moduleName, sym->Name, line.FileName, line.LineNumber,
                            static_cast<unsigned long long>(displacement));
                continue;
            }
            std::printf("%s -> %s!%s  +0x%llX\n", argv[i], moduleName, sym->Name,
                        static_cast<unsigned long long>(displacement));
            continue;
        }
        std::printf("%s -> %s  <无符号>\n", argv[i], moduleName);
    }
    SymCleanup(GetCurrentProcess());
    return 0;
}
