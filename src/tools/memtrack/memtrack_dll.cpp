// MemTrack.dll —— 可注入到运行中进程的分配归因器
//
// 用法 (推荐由 memtrack_inject.exe 驱动):
//   1) LoadLibrary("MemTrack.dll")            -> 拿到 DLL 基址
//   2) 调用导出的 MemTrackStart()              -> 开始记录
//   3) 需要结束时调用 MemTrackStop()            -> 落盘报告
//
// 也支持环境变量自动配置:
//   MEMTRACK_OUT         报告输出路径 (默认 DLL 同目录 memtrack-<pid>.json)
//   MEMTRACK_MIN_BYTES   记录阈值 (默认 1048576)
//   MEMTRACK_STACK_DEPTH 栈帧数 (默认 24)
//   MEMTRACK_SYMBOL_PATH 符号搜索路径
//   MEMTRACK_FLUSH_SEC   定时落盘间隔秒数 (默认 10)
//   MEMTRACK_AUTOSTART   置 1 时 DLL 加载后自动开始

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "memtrack.h"

#include <cstdlib>
#include <string>

namespace {

HMODULE g_module = nullptr;
memtrack::Options g_options;
bool g_started = false;

std::wstring widen(const char *s)
{
    if (!s)
        return std::wstring();
    const int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
    if (n <= 0)
        return std::wstring();
    std::wstring out(static_cast<size_t>(n - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s, -1, out.data(), n);
    return out;
}

std::string narrow(const std::wstring &s)
{
    if (s.empty())
        return std::string();
    const int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (n <= 0)
        return std::string();
    std::string out(static_cast<size_t>(n - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.c_str(), -1, out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring moduleDirectory(HMODULE module)
{
    wchar_t path[MAX_PATH * 2];
    const DWORD n = GetModuleFileNameW(module, path, MAX_PATH * 2);
    if (!n)
        return std::wstring();
    std::wstring p(path, n);
    const size_t slash = p.find_last_of(L"\\/");
    if (slash == std::wstring::npos)
        return std::wstring();
    return p.substr(0, slash);
}

void loadOptions()
{
    g_options = memtrack::Options();

    char buf[4096] = {0};
    DWORD n = GetEnvironmentVariableA("MEMTRACK_MIN_BYTES", buf, sizeof(buf));
    if (n > 0 && n < sizeof(buf))
        g_options.minBytes = std::strtoull(buf, nullptr, 10);

    n = GetEnvironmentVariableA("MEMTRACK_STACK_DEPTH", buf, sizeof(buf));
    if (n > 0 && n < sizeof(buf))
        g_options.stackDepth = std::atoi(buf);

    n = GetEnvironmentVariableA("MEMTRACK_SYMBOL_PATH", buf, sizeof(buf));
    if (n > 0 && n < sizeof(buf))
        g_options.symbolPath = buf;

    n = GetEnvironmentVariableA("MEMTRACK_FLUSH_SEC", buf, sizeof(buf));
    if (n > 0 && n < sizeof(buf))
        g_options.flushIntervalSec = std::atoi(buf);

    n = GetEnvironmentVariableA("MEMTRACK_OUT", buf, sizeof(buf));
    if (n > 0 && n < sizeof(buf)) {
        g_options.outputPath = buf;
    } else {
        wchar_t path[MAX_PATH * 2];
        swprintf_s(path, L"%s\\memtrack-%lu.json", moduleDirectory(g_module).c_str(),
                   static_cast<unsigned long>(GetCurrentProcessId()));
        g_options.outputPath = narrow(path);
    }
}

DWORD WINAPI autoStartThread(LPVOID)
{
    Sleep(50);   // 等 LoadLibrary 的 loader lock 释放
    loadOptions();
    g_started = memtrack::start(g_options);
    return 0;
}

} // namespace

extern "C" __declspec(dllexport) void WINAPI MemTrackStart()
{
    if (g_started)
        return;
    loadOptions();
    g_started = memtrack::start(g_options);
}

extern "C" __declspec(dllexport) void WINAPI MemTrackStop()
{
    if (!g_started)
        return;
    memtrack::stop();
    g_started = false;
}

extern "C" __declspec(dllexport) void WINAPI MemTrackDump()
{
    if (g_started)
        memtrack::dump(g_options.outputPath);
}

extern "C" __declspec(dllexport) unsigned long WINAPI MemTrackRecordCount()
{
    return static_cast<unsigned long>(memtrack::recordedCount());
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID reserved)
{
    (void)reserved;
    switch (reason) {
    case DLL_PROCESS_ATTACH: {
        g_module = module;
        DisableThreadLibraryCalls(module);
        char flag[16] = {0};
        const DWORD n = GetEnvironmentVariableA("MEMTRACK_AUTOSTART", flag, sizeof(flag));
        if (n > 0 && n < sizeof(flag) && std::atoi(flag) == 1) {
            // DllMain 里不能做重活, 交给一个线程
            HANDLE th = CreateThread(nullptr, 0, autoStartThread, nullptr, 0, nullptr);
            if (th)
                CloseHandle(th);
        }
        break;
    }
    case DLL_PROCESS_DETACH:
        // 进程退出时来不及做复杂操作, 只尽量把已有记录落盘
        if (g_started) {
            memtrack::stop();
            g_started = false;
        }
        break;
    default:
        break;
    }
    return TRUE;
}
