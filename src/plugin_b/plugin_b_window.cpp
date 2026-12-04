#include "plugin_b_window.h"

#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

#include <QThread>

namespace uitest {
namespace plugin_b {

PluginBWorker::PluginBWorker(QObject* parent)
    : QThread(parent)
{
    setObjectName(QStringLiteral("PluginBWorker"));
}

PluginBWorker::~PluginBWorker()
{
    requestStop();
    // 必须 join: 线程体 (run) 的代码在 DLL 里, DLL 被卸载后线程还在跑就是崩溃
    if (isRunning()) {
        wait();
    }
}

void PluginBWorker::run()
{
    int count = 0;
    while (!m_stop.load(std::memory_order_relaxed)) {
        ++count;
        m_count.store(count, std::memory_order_relaxed);
        emit heartbeat(count);
        // 粗粒度休眠, 不占用 CPU; 真实项目里换成条件变量可以在毫秒级唤醒
        msleep(20);
    }
}

PluginBWindow::PluginBWindow(QWidget* parent)
    : QWidget(parent)
    , m_label(new QLabel(this))
    , m_button(new QPushButton(QStringLiteral("插件 B: 请求宿主动作"), this))
    , m_worker(new PluginBWorker(this))
{
    setWindowTitle(QStringLiteral("UI 插件 B"));
    setMinimumSize(360, 140);

    auto* layout = new QVBoxLayout(this);
    layout->addWidget(m_label);
    layout->addWidget(m_button);

    // 跨线程信号: worker 在子线程发, 窗口在 GUI 线程收 (队列连接)
    connect(m_worker, &PluginBWorker::heartbeat,
            this, &PluginBWindow::onBeat, Qt::QueuedConnection);
    connect(&m_timer, &QTimer::timeout, this, &PluginBWindow::onTick);
    connect(m_button, &QPushButton::clicked, this, [this] {
        m_label->setText(QStringLiteral("插件 B: 收到宿主点击, beat = %1").arg(beatCount()));
    });

    m_timer.setInterval(50);
    m_timer.start();
    m_worker->start();
    onTick();
}

PluginBWindow::~PluginBWindow()
{
    // 窗口析构时先停线程, 再由 QObject 析构删除 worker 子对象
    stopWorker();
}

int PluginBWindow::beatCount() const
{
    return m_worker ? m_worker->beatCount() : 0;
}

bool PluginBWindow::workerRunning() const
{
    return m_worker && m_worker->isRunning();
}

int PluginBWindow::stopWorker()
{
    if (!m_worker) {
        return 0;
    }
    m_worker->requestStop();
    if (m_worker->isRunning()) {
        m_worker->wait();
    }
    return m_worker->isRunning() ? 1 : 0;
}

void PluginBWindow::onBeat(int count)
{
    m_label->setText(QStringLiteral("插件 B 运行中, heartbeat = %1").arg(count));
}

void PluginBWindow::onTick()
{
    ++m_tickCount;
    emit ticked(m_tickCount);
}

} // namespace plugin_b
} // namespace uitest
