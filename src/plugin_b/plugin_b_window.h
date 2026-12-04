#pragma once

#include <QThread>
#include <QTimer>
#include <QWidget>

#include <atomic>

class QLabel;
class QPushButton;

namespace uitest {
namespace plugin_b {

/// 插件 B 内部的后台线程。
/// 线程是 DLL 里最容易在卸载时出事的东西: 线程代码段在 DLL 里,
/// 线程没停就 FreeLibrary, 下一条指令就跳到已释放的页上。
/// 所以宿主在卸载前会检查 activeThreadCount() 必须为 0。
class PluginBWorker final : public QThread
{
    Q_OBJECT
public:
    explicit PluginBWorker(QObject* parent = nullptr);
    ~PluginBWorker() override;

    void requestStop() { m_stop.store(true, std::memory_order_relaxed); }
    int  beatCount() const { return m_count.load(std::memory_order_relaxed); }

signals:
    void heartbeat(int count);

protected:
    void run() override;

private:
    std::atomic_bool m_stop{false};
    std::atomic_int  m_count{0};
};

/// 插件 B 的界面: 定时器 + 后台线程心跳
class PluginBWindow final : public QWidget
{
    Q_OBJECT
public:
    explicit PluginBWindow(QWidget* parent = nullptr);
    ~PluginBWindow() override;

    int  beatCount() const;
    /// 后台线程是否还在跑 (只读查询, 不产生副作用)
    bool workerRunning() const;
    /// 请求后台线程退出并等待其结束, 返回停止后仍在运行的线程数
    int  stopWorker();

signals:
    void ticked(int count);

private:
    void onBeat(int count);
    void onTick();

    QLabel*        m_label   = nullptr;
    QPushButton*   m_button  = nullptr;
    QTimer         m_timer;
    PluginBWorker* m_worker  = nullptr;
    int            m_tickCount = 0;
};

} // namespace plugin_b
} // namespace uitest
