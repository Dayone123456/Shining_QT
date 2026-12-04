#include <windows.h>  // 必须放在 Qt 头文件之前, 配合 NOMINMAX 使用

#include <plugin_interface.h>

#include "plugin_b_window.h"

#include <QSet>
#include <QWidget>

namespace uitest {
namespace plugin_b {
namespace {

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

class PluginBInstance final : public IUiPlugin
{
public:
    ~PluginBInstance() override
    {
        const QSet<QWidget*> widgets = liveRegistry();
        for (QWidget* w : widgets) {
            auto* bw = qobject_cast<PluginBWindow*>(w);
            if (bw) {
                bw->stopWorker();
            }
            w->setParent(nullptr);
            delete w;
        }
        liveRegistry().clear();
    }

    PluginInfo info() const override
    {
        PluginInfo pi;
        pi.abiVersion  = kPluginAbiVersion;
        pi.name        = "ui_plugin_b";
        pi.version     = "1.0.0";
        pi.description = "UI 插件 B: QWidget + 定时器 + 后台工作线程";
        return pi;
    }

    void setLiveCountCallback(LiveCountCallback callback, void* ctx) override
    {
        g_liveCallback    = callback;
        g_liveCallbackCtx = ctx;
    }

    void* createUi(void* hostContainer) override
    {
        auto* w = new PluginBWindow(static_cast<QWidget*>(hostContainer));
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
        if (auto* bw = qobject_cast<PluginBWindow*>(w)) {
            bw->stopWorker();
        }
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
        // 停掉所有还活着的窗口里的线程
        const QSet<QWidget*> widgets = liveRegistry();
        for (QWidget* w : widgets) {
            if (auto* bw = qobject_cast<PluginBWindow*>(w)) {
                bw->stopWorker();
            }
        }
    }

    int activeThreadCount() const override
    {
        int count = 0;
        const QSet<QWidget*> widgets = liveRegistry();
        for (QWidget* w : widgets) {
            if (auto* bw = qobject_cast<PluginBWindow*>(w)) {
                count += bw->workerRunning() ? 1 : 0;
            }
        }
        return count;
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

} // namespace plugin_b
} // namespace uitest

extern "C" {

UI_PLUGIN_API uitest::IUiPlugin* UI_PLUGIN_CALL createUiPlugin()
{
    return new uitest::plugin_b::PluginBInstance();
}

UI_PLUGIN_API int UI_PLUGIN_CALL uiPluginAbiVersion()
{
    return uitest::kPluginAbiVersion;
}

} // extern "C"
