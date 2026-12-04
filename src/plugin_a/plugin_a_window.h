#pragma once

#include <QTimer>
#include <QWidget>

class QLabel;
class QPushButton;

namespace uitest {
namespace plugin_a {

/// 插件 A 的界面: 定时器驱动的计数器 + 一个会向宿主发信号的按钮
class PluginAWindow final : public QWidget
{
    Q_OBJECT
public:
    explicit PluginAWindow(QWidget* parent = nullptr);
    ~PluginAWindow() override;

    int tickCount() const { return m_tickCount; }

signals:
    /// 定时器每跳一次发一次, 宿主可以用它验证跨模块信号通路
    void ticked(int count);

    /// 按钮点击, 宿主可以用它验证跨模块信号通路
    void hostActionRequested(const QString& text);

private:
    void onTick();
    void onButtonClicked();

    QLabel*      m_label   = nullptr;
    QPushButton* m_button  = nullptr;
    QTimer       m_timer;
    int          m_tickCount = 0;
};

} // namespace plugin_a
} // namespace uitest
