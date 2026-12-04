#include "plugin_loader.h"
#include "module_probe.h"

#include <QFileInfo>

namespace uitest {

namespace {

using CreatePluginFn = IUiPlugin* (UI_PLUGIN_CALL*)();
using AbiVersionFn   = int (UI_PLUGIN_CALL*)();

} // namespace

PluginLoader::PluginLoader(const QString& dllPath)
    : m_path(QFileInfo(dllPath).absoluteFilePath())
    , m_name(QFileInfo(dllPath).completeBaseName())
{
}

PluginLoader::~PluginLoader()
{
    if (!m_loaded) {
        return;
    }
    // 兜底收尾: 把还活着的 UI 全部销毁, 再走正常卸载流程
    const QList<void*> handles = m_handles.values();
    for (void* h : handles) {
        if (m_plugin) {
            m_plugin->destroyUi(h);
        }
    }
    m_handles.clear();
    unload();
}

bool PluginLoader::load(QString* error)
{
    QString localError;
    auto fail = [&](const QString& msg) {
        if (error) {
            *error = msg;
        }
        return false;
    };

    if (m_loaded) {
        return fail(QStringLiteral("插件已经加载: %1").arg(m_path));
    }
    if (!QFileInfo::exists(m_path)) {
        return fail(QStringLiteral("找不到 DLL: %1").arg(m_path));
    }

    m_library.setFileName(m_path);
    if (!m_library.load()) {
        return fail(QStringLiteral("QLibrary::load() 失败: %1").arg(m_library.errorString()));
    }

    auto createFn = reinterpret_cast<CreatePluginFn>(m_library.resolve("createUiPlugin"));
    auto abiFn    = reinterpret_cast<AbiVersionFn>(m_library.resolve("uiPluginAbiVersion"));
    if (!createFn || !abiFn) {
        m_library.unload();
        return fail(QStringLiteral("DLL 里缺少约定的导出函数 createUiPlugin / uiPluginAbiVersion"));
    }

    const int abi = abiFn();
    if (abi != kPluginAbiVersion) {
        m_library.unload();
        return fail(QStringLiteral("ABI 版本不匹配: DLL=%1, 宿主=%2").arg(abi).arg(kPluginAbiVersion));
    }

    m_plugin = createFn();
    if (!m_plugin) {
        m_library.unload();
        return fail(QStringLiteral("createUiPlugin() 返回空指针"));
    }

    const PluginInfo info = m_plugin->info();
    if (info.abiVersion != kPluginAbiVersion) {
        delete m_plugin;
        m_plugin = nullptr;
        m_library.unload();
        return fail(QStringLiteral("插件自述 ABI 版本不匹配: %1").arg(info.abiVersion));
    }

    m_loaded = true;
    return true;
}

PluginLoader::Outcome PluginLoader::unload()
{
    Outcome r;
    if (!m_loaded) {
        r.message = QStringLiteral("插件未加载");
        return r;
    }

    // ---- 守卫 1: 插件还有没销毁的 UI ----
    const int live = m_plugin ? m_plugin->liveUiCount() : 0;
    if (live > 0) {
        r.message = QStringLiteral("拒绝卸载: 插件仍有 %1 个 UI 未销毁").arg(live);
        return r;
    }

    // ---- 守卫 2: 宿主自己还持有句柄 ----
    if (!m_handles.isEmpty()) {
        r.message = QStringLiteral("拒绝卸载: 宿主仍持有 %1 个句柄").arg(m_handles.size());
        return r;
    }

    // ---- 守卫 3: DLL 里还有后台线程 ----
    const int threads = m_plugin ? m_plugin->activeThreadCount() : 0;
    if (threads > 0) {
        r.message = QStringLiteral("拒绝卸载: 插件仍有 %1 个后台线程在运行").arg(threads);
        return r;
    }

    // ---- 正常卸载 ----
    if (m_plugin) {
        m_plugin->shutdown();      // 停线程 / 停定时器
        delete m_plugin;            // 虚析构在 DLL 内, DLL 此刻仍然加载
        m_plugin = nullptr;
    }

    const bool freed = m_library.unload();
    m_loaded = false;
    if (!freed) {
        r.message = QStringLiteral("QLibrary::unload() 返回 false");
        return r;
    }

    r.ok = true;
    return r;
}

void* PluginLoader::createUi(void* hostContainer)
{
    if (!m_plugin) {
        return nullptr;
    }
    void* handle = m_plugin->createUi(hostContainer);
    if (handle) {
        m_handles.insert(handle);
    }
    return handle;
}

bool PluginLoader::destroyUi(void* uiHandle)
{
    if (!m_plugin || !uiHandle) {
        return false;
    }
    m_plugin->destroyUi(uiHandle);
    m_handles.remove(uiHandle);
    return true;
}

int PluginLoader::liveUiCount() const
{
    return m_plugin ? m_plugin->liveUiCount() : 0;
}

int PluginLoader::activeThreadCount() const
{
    return m_plugin ? m_plugin->activeThreadCount() : 0;
}

bool PluginLoader::moduleGone() const
{
    return !ModuleProbe::isModuleLoaded(m_path);
}

} // namespace uitest
