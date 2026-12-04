#include "gui_window.h"

#include "module_probe.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QResizeEvent>
#include <QTimer>
#include <QVBoxLayout>

namespace uitest {

HostWindow::HostWindow(const QString& pluginDir, QWidget* parent)
    : QWidget(parent)
    , m_pluginDir(pluginDir)
    , m_loaderA(pluginDir + QStringLiteral("/ui_plugin_a.dll"))
    , m_loaderB(pluginDir + QStringLiteral("/ui_plugin_b.dll"))
{
    setWindowTitle(QStringLiteral("Qt UI DLL 动态加载 / 卸载 演示"));
    resize(920, 660);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(10, 10, 10, 10);
    root->setSpacing(8);

    m_banner = new QLabel(this);
    m_banner->setTextFormat(Qt::RichText);
    m_banner->setWordWrap(true);
    m_banner->setMinimumHeight(52);
    m_banner->setStyleSheet("QLabel { background:#fffbe6; border:1px solid #e0d5a0; padding:6px; }");
    root->addWidget(m_banner);

    // 插件 UI 的容器: 刻意不带布局。
    // 宿主不把跨模块控件塞进 QLayout / QStackedWidget, 避免布局项跨模块悬垂。
    m_container = new QWidget(this);
    m_container->setStyleSheet("background:#f2f2f2; border:1px solid #b8b8b8;");
    root->addWidget(m_container, 1);

    m_status = new QLabel(this);
    m_status->setTextFormat(Qt::PlainText);
    m_status->setStyleSheet("QLabel { background:#eef3f8; border:1px solid #c0ccd8; padding:6px; }");
    root->addWidget(m_status);

    auto* buttons = new QHBoxLayout;
    m_btnLoad   = new QPushButton(QStringLiteral("① 加载两个插件"), this);
    m_btnUnload = new QPushButton(QStringLiteral("② 卸载两个插件 (真正卸载)"), this);
    m_btnUnsafe = new QPushButton(QStringLiteral("③ 违规卸载试试 (带活 UI, 看守卫拒绝)"), this);
    buttons->addWidget(m_btnLoad);
    buttons->addWidget(m_btnUnload);
    buttons->addWidget(m_btnUnsafe);
    buttons->addStretch(1);
    root->addLayout(buttons);

    connect(m_btnLoad,   &QPushButton::clicked, this, &HostWindow::onLoadClicked);
    connect(m_btnUnload, &QPushButton::clicked, this, &HostWindow::onUnloadClicked);
    connect(m_btnUnsafe, &QPushButton::clicked, this, &HostWindow::onTryUnsafeUnload);

    m_timer = new QTimer(this);
    m_timer->setInterval(200);
    connect(m_timer, &QTimer::timeout, this, &HostWindow::refreshStatus);
    m_timer->start();

    setBanner(QStringLiteral(
        "<b>两个 UI 插件 DLL 的动态加载 / 卸载演示</b><br>"
        "点 <b>①</b> 加载 <code>ui_plugin_a.dll</code> / <code>ui_plugin_b.dll</code> 并把它们的界面嵌进来;"
        "点 <b>②</b> 销毁插件界面并真正卸载 DLL (状态栏会显示模块已从进程里消失);"
        "点 <b>③</b> 在插件界面还活着时强行卸载 —— 守卫会拒绝并给出原因。"));
    refreshStatus();
}

HostWindow::~HostWindow()
{
    // 析构兜底: 先销毁插件 UI, 再卸载 DLL, 顺序不能反
    if (m_uiA) {
        m_loaderA.destroyUi(m_uiA);
        m_uiA = nullptr;
    }
    if (m_uiB) {
        m_loaderB.destroyUi(m_uiB);
        m_uiB = nullptr;
    }
    m_loaderB.unload();
    m_loaderA.unload();
}

bool HostWindow::loadPlugins()
{
    QString err;
    if (!m_loaderA.load(&err)) {
        setBanner(QStringLiteral("<b style='color:#b00020;'>插件 A 加载失败:</b> %1")
                      .arg(err.toHtmlEscaped()));
        return false;
    }
    if (!m_loaderB.load(&err)) {
        m_loaderA.unload();
        setBanner(QStringLiteral("<b style='color:#b00020;'>插件 B 加载失败:</b> %1")
                      .arg(err.toHtmlEscaped()));
        return false;
    }

    m_uiA = m_loaderA.createUi(m_container);
    m_uiB = m_loaderB.createUi(m_container);
    if (!m_uiA || !m_uiB) {
        setBanner(QStringLiteral("<b style='color:#b00020;'>创建插件界面失败</b>"));
        return false;
    }

    // 字符串形式的 connect: 宿主不共享插件的 moc 头文件也能订阅信号
    connect(static_cast<QObject*>(m_uiA), SIGNAL(ticked(int)), this, SLOT(onTickA(int)));
    connect(static_cast<QObject*>(m_uiB), SIGNAL(ticked(int)), this, SLOT(onTickB(int)));

    layoutPluginUis();
    // 子控件默认是隐藏的, 必须显式 show 才会显示出来
    static_cast<QWidget*>(m_uiA)->show();
    static_cast<QWidget*>(m_uiB)->show();
    setBanner(QStringLiteral(
        "<b style='color:#0a7d28;'>两个插件已加载</b> —— 下方是插件 A / 插件 B 自己的界面, "
        "各自独立计时。<br>现在点 <b>③</b> 试试违规卸载, 或点 <b>②</b> 真正卸载。"));
    return true;
}

bool HostWindow::unloadPlugins()
{
    if (m_uiA) {
        m_loaderA.destroyUi(m_uiA);
        m_uiA = nullptr;
    }
    if (m_uiB) {
        m_loaderB.destroyUi(m_uiB);
        m_uiB = nullptr;
    }
    m_tickA = 0;
    m_tickB = 0;

    const PluginLoader::Outcome b = m_loaderB.unload();
    const PluginLoader::Outcome a = m_loaderA.unload();

    const bool goneA = m_loaderA.moduleGone();
    const bool goneB = m_loaderB.moduleGone();

    setBanner(QStringLiteral(
        "<b style='color:#0a7d28;'>卸载完成</b> —— 插件界面已销毁, DLL 已卸载。<br>"
        "模块是否还在进程里: A=<b>%1</b>, B=<b>%2</b>"
        " &nbsp;|&nbsp; 卸载结果: A=%3, B=%4")
                  .arg(goneA ? QStringLiteral("已消失") : QStringLiteral("仍在"))
                  .arg(goneB ? QStringLiteral("已消失") : QStringLiteral("仍在"))
                  .arg(a.ok ? QStringLiteral("成功") : a.message)
                  .arg(b.ok ? QStringLiteral("成功") : b.message));
    return a.ok && b.ok;
}

void HostWindow::tryUnsafeUnload()
{
    onTryUnsafeUnload();
}

void HostWindow::onLoadClicked()
{
    if (m_loaderA.isLoaded() || m_loaderB.isLoaded()) {
        setBanner(QStringLiteral("插件已经在加载状态, 先点 <b>②</b> 卸载再加载。"));
        return;
    }
    loadPlugins();
}

void HostWindow::onUnloadClicked()
{
    if (!m_loaderA.isLoaded() && !m_loaderB.isLoaded()) {
        setBanner(QStringLiteral("当前没有加载任何插件。"));
        return;
    }
    unloadPlugins();
}

void HostWindow::onTryUnsafeUnload()
{
    if (!m_loaderA.isLoaded()) {
        setBanner(QStringLiteral("请先加载插件 (点 <b>①</b>) 再试。"));
        return;
    }
    // 故意在插件界面还活着的时候要求卸载 —— 守卫应该拒绝
    const PluginLoader::Outcome r = m_loaderA.unload();
    if (r.ok) {
        setBanner(QStringLiteral("<b style='color:#b00020;'>意外: 违规卸载被放行了</b>"));
        return;
    }
    setBanner(QStringLiteral(
        "<b style='color:#b00020;'>守卫拒绝了这次卸载</b> —— %1<br>"
        "插件界面和 DLL 都完好无损, 界面还在正常计时。这正是顺序约束被强制执行的效果。")
                  .arg(r.message.toHtmlEscaped()));
}

void HostWindow::onTickA(int count)
{
    m_tickA = count;
}

void HostWindow::onTickB(int count)
{
    m_tickB = count;
}

void HostWindow::refreshStatus()
{
    auto describe = [this](PluginLoader& loader, int tick) {
        if (!loader.isLoaded()) {
            return QStringLiteral("未加载");
        }
        return QStringLiteral("已加载 | 模块在进程内=%1 | 活对象=%2 | tick=%3")
            .arg(ModuleProbe::isModuleLoaded(loader.path()) ? QStringLiteral("是") : QStringLiteral("否"))
            .arg(loader.liveUiCount())
            .arg(tick);
    };
    m_status->setText(QStringLiteral("插件 A: %1        插件 B: %2")
                          .arg(describe(m_loaderA, m_tickA), describe(m_loaderB, m_tickB)));
}

void HostWindow::layoutPluginUis()
{
    if (!m_container) {
        return;
    }
    const int w = m_container->width();
    const int h = m_container->height();
    const int half = h / 2;
    if (m_uiA) {
        static_cast<QWidget*>(m_uiA)->setGeometry(8, 8, qMax(360, w - 16), qMax(140, half - 12));
    }
    if (m_uiB) {
        static_cast<QWidget*>(m_uiB)->setGeometry(8, half + 4, qMax(360, w - 16), qMax(140, half - 12));
    }
}

void HostWindow::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    layoutPluginUis();
}

void HostWindow::setBanner(const QString& html)
{
    m_banner->setText(html);
}

} // namespace uitest
