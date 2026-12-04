#include <windows.h>  // 必须放在 Qt 头文件之前, 配合 NOMINMAX 使用

#include <plugin_interface.h>

#include "plugin_a_window.h"

#include <QSet>
#include <QWidget>

namespace uitest {
namespace plugin_a {
namespace {

/// 进程内"活着的插件 UI"登记表。
/// 放在 DLL 的静态对象里: DLL 被卸载时它跟着消失, 卸载前计数必须归零。
/// 这张表同时用来兜底 —— 宿主忘了 destroyUi 时, 插件实例析构里自己清理,
/// 绝不允许 QWidget 泄漏到 DLL 之外 (跨模块 delete 是定时炸弹)。
QSet<QWidget*>& liveRegistry()
{
    static QSet<QWidget*> registry;
    return registry;
}

LiveCountCallback g_liveCallback = nullptr;
void*             g_liveCallbackCtx = nullptr;

void notifyLiveCount(int delta)
{
    if (g_liveCallback) {
        g_liveCallback(g_liveCallbackCtx, delta);
    }
}

} // namespace

class PluginAInstance final : public IUiPlugin
{
public:
    ~PluginAInstance() override
    {
        // 兜底清理: 在 DLL 内部把残留 UI 全部销毁, 保证不跨模块泄漏
        const QSet<QWidget*> widgets = liveRegistry();
        for (QWidget* w : widgets) {
            w->setParent(nullptr);
            delete w;
        }
        liveRegistry().clear();
    }

    PluginInfo info() const override
    {
        PluginInfo pi;
        pi.abiVersion  = kPluginAbiVersion;
        pi.name        = "ui_plugin_a";
        pi.version     = "1.0.0";
        pi.description = "UI 插件 A: QWidget + 定时器 + 跨模块信号";
        return pi;
    }

    void setLiveCountCallback(LiveCountCallback callback, void* ctx) override
    {
        g_liveCallback    = callback;
        g_liveCallbackCtx = ctx;
    }

    void* createUi(void* hostContainer) override
    {
        auto* w = new PluginAWindow(static_cast<QWidget*>(hostContainer));
        liveRegistry().insert(w);
        notifyLiveCount(+1);
        return w;
    }

    void destroyUi(void* uiHandle) override
    {
        if (!uiHandle) {
            return;
        }
        auto* w = static_cast<QWidget*>(uiHandle);
        const bool tracked = liveRegistry().remove(w);
        // 先摘掉父对象, 宿主容器之后就不会再二次删除它
        w->setParent(nullptr);
        delete w;
        if (tracked) {
            notifyLiveCount(-1);
        }
    }

    int liveUiCount() const override
    {
        return static_cast<int>(liveRegistry().size());
    }

    void shutdown() override
    {
        // 插件 A 没有后台线程, 定时器随窗口析构一起销毁
    }

    int activeThreadCount() const override
    {
        return 0;
    }

    void* qtCoreModuleBase() const override
    {
        return reinterpret_cast<void*>(::GetModuleHandleW(L"Qt6Core.dll"));
    }

    void* qtWidgetsModuleBase() const override
    {
        return reinterpret_cast<void*>(::GetModuleHandleW(L"Qt6Widgets.dll"));
    }
};

} // namespace plugin_a
} // namespace uitest

extern "C" {

UI_PLUGIN_API uitest::IUiPlugin* UI_PLUGIN_CALL createUiPlugin()
{
    return new uitest::plugin_a::PluginAInstance();
}

UI_PLUGIN_API int UI_PLUGIN_CALL uiPluginAbiVersion()
{
    return uitest::kPluginAbiVersion;
}

} // extern "C"
