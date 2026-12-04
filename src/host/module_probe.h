#pragma once

#include <QString>

namespace uitest {

/// 直接问 Windows 内核模块加载器: 这个 DLL 现在到底还在不在进程里。
/// 这是判断"真的卸载了"最硬的证据 —— QLibrary::unload() 返回 true
/// 只代表 FreeLibrary 成功递减了引用计数, 不代表模块真的从进程里消失。
class ModuleProbe
{
public:
    /// 模块是否仍被加载
    static bool isModuleLoaded(const QString& absolutePath);

    /// 模块基址 (未加载返回 nullptr)
    static void* moduleBase(const QString& absolutePath);

    /// 按模块名取基址 (例如 Qt6Core.dll), 未加载返回 nullptr
    static void* namedModuleBase(const QString& moduleName);

    /// 当前进程已加载的模块数量 (-1 表示查询失败)
    static int loadedModuleCount();

    /// 尝试把 DLL 改名再改回来, 观察文件是否被加载器占用。
    /// 注意: 现代 Windows 允许重命名已加载的 DLL, 所以这个结果仅供参考。
    static bool probeFileRename(const QString& absolutePath, QString* detail);

    /// 进程私有内存 (字节)
    static quint64 privateBytes();

    /// 进程工作集 (字节)
    static quint64 workingSetBytes();
};

} // namespace uitest
