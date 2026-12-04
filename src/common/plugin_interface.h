// =============================================================================
//  UI 插件 ABI 接口 (宿主 <-> 插件 唯一的契约)
//
//  设计约束 (全部是为了让 DLL 能够被真正卸载, 而不是"看起来卸载了"):
//
//  1) 接口里不出现任何 Qt 类型。
//     只用 void* 传递 QWidget*, 宿主与插件不需要共享 moc 头文件,
//     也不受 Qt 版本 / 编译选项差异影响。
//
//  2) 接口不继承 QObject。
//     纯 C++ 抽象类, 没有元对象, 没有 qobject_cast, 不会在 DLL 卸载后
//     留下指向已卸载代码段的 metaObject 指针。
//
//  3) 对象的销毁权归插件 (createUi / destroyUi 成对出现)。
//     宿主永远不直接 delete 插件创建的对象, 因为 delete 会走到 DLL 里的
//     虚析构 / deleting destructor —— 只要 DLL 已被卸载, 这就是野指针崩溃。
//     由插件在 DLL 内部完成 "setParent(nullptr) + delete", 整个过程
//     vtable 始终有效。
//
//  4) 插件实例本身也必须在 DLL 卸载之前 delete。
//     IUiPlugin 的虚表在 DLL 里, 卸载后再调用任何虚函数都是野指针。
//
//  5) 回调方向只有插件 -> 宿主 (LiveCountCallback),
//     宿主回调代码在宿主 EXE 里, DLL 卸载后依然有效, 可以安全地在
//     DLL 的静态对象析构阶段回调。
//
//  6) 版本协商: 宿主加载后先读 uiPluginAbiVersion(), 与 kPluginAbiVersion
//     不一致直接拒绝加载, 避免结构体布局不匹配导致的内存踩踏。
// =============================================================================
#ifndef UITEST_PLUGIN_INTERFACE_H
#define UITEST_PLUGIN_INTERFACE_H

#if defined(_WIN32)
#  define UI_PLUGIN_CALL __cdecl
#else
#  define UI_PLUGIN_CALL
#endif

// 宿主侧不使用 dllimport: 符号是运行时用 QLibrary::resolve 动态解析的,
// 宿主链接阶段根本不需要这两个函数的导入库。
#if defined(UI_PLUGIN_BUILD)
#  define UI_PLUGIN_API __declspec(dllexport)
#else
#  define UI_PLUGIN_API
#endif

namespace uitest {

/// 插件 ABI 版本, 宿主与插件必须完全一致
inline constexpr int kPluginAbiVersion = 1;

/// 插件自述信息
struct PluginInfo
{
    int         abiVersion   = 0;
    const char* name         = "";
    const char* version      = "";
    const char* description  = "";
};

/// 宿主提供的计数回调: 插件每创建一个 UI 对象 +1, 销毁一个 -1。
/// 用于跨 DLL 边界统计"活着的插件对象数", 即使插件已经被卸载也能观察。
using LiveCountCallback = void (*)(void* ctx, int delta);

/// 插件接口
class IUiPlugin
{
public:
    virtual ~IUiPlugin() = default;

    /// 插件自述信息
    virtual PluginInfo info() const = 0;

    /// 注册宿主计数回调 (可传 nullptr 取消)
    virtual void setLiveCountCallback(LiveCountCallback callback, void* ctx) = 0;

    /// 在宿主容器 (实际是 QWidget*) 里创建插件 UI。
    /// 返回不透明句柄 (实际是 QWidget*), 由 destroyUi 负责销毁。
    virtual void* createUi(void* hostContainer) = 0;

    /// 销毁 createUi 返回的句柄。必须在 DLL 仍然加载时调用。
    virtual void destroyUi(void* uiHandle) = 0;

    /// 当前还活着的插件 UI 数量。宿主据此决定能不能卸载。
    virtual int liveUiCount() const = 0;

    /// 停止插件内部的后台线程 / 定时器等。卸载前必须调用且必须返回 0 线程。
    virtual void shutdown() = 0;

    /// 插件内部仍在运行的后台线程数
    virtual int activeThreadCount() const = 0;

    /// 插件看到的 Qt 模块基址, 用于确认宿主与插件共用同一份 Qt DLL
    virtual void* qtCoreModuleBase() const = 0;
    virtual void* qtWidgetsModuleBase() const = 0;
};

extern "C" {

/// 创建插件实例 (宿主通过 QLibrary::resolve 取到后调用)
UI_PLUGIN_API IUiPlugin* UI_PLUGIN_CALL createUiPlugin();

/// 插件 ABI 版本, 宿主加载后立即校验
UI_PLUGIN_API int UI_PLUGIN_CALL uiPluginAbiVersion();

} // extern "C"

} // namespace uitest

#endif // UITEST_PLUGIN_INTERFACE_H
