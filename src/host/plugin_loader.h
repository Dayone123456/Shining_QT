#pragma once

#include <QLibrary>
#include <QSet>
#include <QString>

#include <plugin_interface.h>

namespace uitest {

/// 一个 UI 插件 DLL 的加载器。
///
/// 这个类的核心价值在于: 把"能安全卸载"从口头约定变成代码约束。
/// 卸载顺序被固定成:
///   1. 检查守卫 (还有 UI 没销毁 / 还有后台线程 / 宿主还持有句柄 -> 直接拒绝)
///   2. plugin->shutdown()  停掉 DLL 内部的后台线程与定时器
///   3. delete plugin        虚析构在 DLL 里, 此时 DLL 还加载着, 不会野指针
///   4. QLibrary::unload()   FreeLibrary, 引用计数归零, 模块真正离开进程
///
/// 任何一步顺序颠倒都会在下一步变成野指针崩溃, 所以顺序写死在代码里。
class PluginLoader
{
public:
    struct Outcome
    {
        bool    ok      = false;
        QString message;
    };

    explicit PluginLoader(const QString& dllPath);
    ~PluginLoader();

    PluginLoader(const PluginLoader&)            = delete;
    PluginLoader& operator=(const PluginLoader&) = delete;

    /// 加载 DLL 并校验 ABI 版本
    bool load(QString* error);

    /// 按安全顺序卸载 (会先做守卫检查)
    Outcome unload();

    bool isLoaded() const { return m_loaded; }
    IUiPlugin* plugin() const { return m_plugin; }
    const QString& path() const { return m_path; }
    const QString& name() const { return m_name; }

    /// 创建插件 UI (句柄由本类登记)
    void* createUi(void* hostContainer);

    /// 销毁插件 UI (销毁动作发生在 DLL 内部)
    bool destroyUi(void* uiHandle);

    int liveUiCount() const;
    int activeThreadCount() const;

    /// DLL 是否已经从进程里消失 (真正的卸载)
    bool moduleGone() const;

    /// 宿主是否还持有句柄
    int pendingHandles() const { return static_cast<int>(m_handles.size()); }

private:
    QString    m_path;
    QString    m_name;
    QLibrary   m_library;
    IUiPlugin* m_plugin = nullptr;
    bool       m_loaded = false;
    QSet<void*> m_handles;
};

} // namespace uitest
