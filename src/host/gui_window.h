#pragma once

#include <QWidget>

#include "plugin_loader.h"

class QLabel;
class QPushButton;
class QTimer;

namespace uitest {

/// 交互式演示窗口。
///
/// 点"加载"能看到两个插件的界面被嵌进宿主窗口;
/// 点"卸载"能看到插件界面消失、DLL 真的从进程里卸载 (状态栏实时显示);
/// 点"违规卸载"能看到守卫拒绝卸载并给出原因 —— 全程不崩。
class HostWindow : public QWidget
{
    Q_OBJECT
public:
    explicit HostWindow(const QString& pluginDir, QWidget* parent = nullptr);
    ~HostWindow() override;

    /// 加载两个插件并把它们的 UI 嵌进来
    bool loadPlugins();

    /// 销毁插件 UI 并卸载两个 DLL
    bool unloadPlugins();

    /// 演示用: 触发一次"违规卸载"尝试, 用来展示守卫的拒绝行为
    void tryUnsafeUnload();

protected:
    void resizeEvent(QResizeEvent* event) override;

private slots:
    void onLoadClicked();
    void onUnloadClicked();
    void onTryUnsafeUnload();
    void onTickA(int count);
    void onTickB(int count);
    void refreshStatus();

private:
    void layoutPluginUis();
    void setBanner(const QString& html);

    QString     m_pluginDir;
    PluginLoader m_loaderA;
    PluginLoader m_loaderB;
    QWidget*    m_container = nullptr;
    void*       m_uiA = nullptr;
    void*       m_uiB = nullptr;
    QLabel*     m_banner = nullptr;
    QLabel*     m_status = nullptr;
    QPushButton* m_btnLoad = nullptr;
    QPushButton* m_btnUnload = nullptr;
    QPushButton* m_btnUnsafe = nullptr;
    QTimer*     m_timer = nullptr;
    int         m_tickA = 0;
    int         m_tickB = 0;
};

} // namespace uitest
