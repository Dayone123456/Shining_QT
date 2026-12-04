#include "plugin_a_window.h"

#include <QFile>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

namespace uitest {
namespace plugin_a {

PluginAWindow::PluginAWindow(QWidget* parent)
    : QWidget(parent)
    , m_label(new QLabel(this))
    , m_button(new QPushButton(QStringLiteral("插件 A: 请求宿主动作"), this))
{
    setWindowTitle(QStringLiteral("UI 插件 A"));
    setMinimumSize(360, 140);

    // 布局完全建立在插件内部, 宿主不会往这个布局里塞东西 ——
    // 这样布局项的生命周期不会跨越 DLL 边界
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(m_label);
    layout->addWidget(m_button);

    // 资源随 DLL 一起加载 / 卸载, 用来验证资源系统没有残留
    QString banner;
    QFile meta(QStringLiteral(":/plugin_a/plugin_a_meta.txt"));
    if (meta.open(QIODevice::ReadOnly | QIODevice::Text)) {
        banner = QString::fromUtf8(meta.readAll()).trimmed();
    }
    if (!banner.isEmpty()) {
        layout->addWidget(new QLabel(banner, this));
    }

    connect(&m_timer, &QTimer::timeout, this, &PluginAWindow::onTick);
    connect(m_button, &QPushButton::clicked, this, &PluginAWindow::onButtonClicked);

    m_timer.setInterval(50);
    m_timer.start();
    onTick();
}

PluginAWindow::~PluginAWindow() = default;

void PluginAWindow::onTick()
{
    ++m_tickCount;
    m_label->setText(QStringLiteral("插件 A 运行中, tick = %1").arg(m_tickCount));
    emit ticked(m_tickCount);
}

void PluginAWindow::onButtonClicked()
{
    emit hostActionRequested(QStringLiteral("plugin-a"));
}

} // namespace plugin_a
} // namespace uitest
