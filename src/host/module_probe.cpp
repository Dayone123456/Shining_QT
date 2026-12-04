#include "module_probe.h"

#include <QFileInfo>

#include <windows.h>

// PSAPI_VERSION 2 才会给出 PROCESS_MEMORY_COUNTERS::PrivateUsage
#ifndef PSAPI_VERSION
#define PSAPI_VERSION 2
#endif
#include <psapi.h>

#include <vector>

namespace uitest {

namespace {

/// 统一走 std::wstring, 避免中文路径在 8 位编码里被截断
std::wstring toWide(const QString& s)
{
    return s.toStdWString();
}

} // namespace

bool ModuleProbe::isModuleLoaded(const QString& absolutePath)
{
    HMODULE mod = nullptr;
    const std::wstring wpath = toWide(absolutePath);

    // UNCHANGED_REFCOUNT: 只查询, 绝不给模块加引用计数
    // (加引用计数的话, 我们自己就把 DLL 钉在进程里了, 永远卸不掉)
    if (::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, wpath.c_str(), &mod)) {
        return mod != nullptr;
    }

    // 路径形式对不上时退回到文件名匹配
    // (同一进程里同名 DLL 正常只应有一份, 出现两份本身就是问题)
    const std::wstring wbase = toWide(QFileInfo(absolutePath).fileName());
    if (::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, wbase.c_str(), &mod)) {
        return mod != nullptr;
    }
    return false;
}

void* ModuleProbe::moduleBase(const QString& absolutePath)
{
    HMODULE mod = nullptr;
    const std::wstring wpath = toWide(absolutePath);
    if (::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, wpath.c_str(), &mod)) {
        return reinterpret_cast<void*>(mod);
    }
    return nullptr;
}

void* ModuleProbe::namedModuleBase(const QString& moduleName)
{
    const std::wstring wname = toWide(moduleName);
    HMODULE mod = ::GetModuleHandleW(wname.c_str());
    return reinterpret_cast<void*>(mod);
}

int ModuleProbe::loadedModuleCount()
{
    static DWORD capacity = 2048;
    std::vector<HMODULE> modules(capacity);
    DWORD needed = 0;

    for (int attempt = 0; attempt < 4; ++attempt) {
        if (::EnumProcessModulesEx(::GetCurrentProcess(), modules.data(),
                                   static_cast<DWORD>(modules.size() * sizeof(HMODULE)),
                                   &needed, LIST_MODULES_ALL)) {
            return static_cast<int>(needed / sizeof(HMODULE));
        }
        if (::GetLastError() != ERROR_INSUFFICIENT_BUFFER || needed == 0) {
            return -1;
        }
        capacity = needed / sizeof(HMODULE) + 64;
        modules.resize(capacity);
    }
    return -1;
}

bool ModuleProbe::probeFileRename(const QString& absolutePath, QString* detail)
{
    const QString tempPath = absolutePath + QStringLiteral(".rename_probe");
    const std::wstring src  = toWide(absolutePath);
    const std::wstring dst  = toWide(tempPath);

    if (!::MoveFileExW(src.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        if (detail) {
            *detail = QStringLiteral("改名失败 (Win32 %1), 文件被占用")
                          .arg(static_cast<uint>(::GetLastError()));
        }
        return false;
    }

    // 改回去, 保证测试不留下副作用
    const bool restored = ::MoveFileExW(dst.c_str(), src.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
    if (detail) {
        *detail = restored ? QStringLiteral("改名成功, 文件未被占用")
                           : QStringLiteral("改名成功但回滚失败");
    }
    return restored;
}

quint64 ModuleProbe::privateBytes()
{
    // PrivateUsage 只存在于 PROCESS_MEMORY_COUNTERS_EX 里
    PROCESS_MEMORY_COUNTERS_EX pmc{};
    pmc.cb = sizeof(pmc);
    if (!::GetProcessMemoryInfo(::GetCurrentProcess(),
                                reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc))) {
        return 0;
    }
    return static_cast<quint64>(pmc.PrivateUsage);
}

quint64 ModuleProbe::workingSetBytes()
{
    PROCESS_MEMORY_COUNTERS_EX pmc{};
    pmc.cb = sizeof(pmc);
    if (!::GetProcessMemoryInfo(::GetCurrentProcess(),
                                reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc))) {
        return 0;
    }
    return static_cast<quint64>(pmc.WorkingSetSize);
}

} // namespace uitest
