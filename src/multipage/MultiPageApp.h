#pragma once

// ---------------------------------------------------------------------------
// MultiPageApp —— 多页面 QML 应用的内存行为模拟器
//
// 存在的意义: 真实项目里"1G 提交量不知道谁分配的", 没法直接下手;
// 这个 harness 故意制造几种典型泄漏, 让内存定位工具链有可验证的标尺:
//   none     —— 正常释放 (对照组: 提交量应该回到基线)
//   image    —— 每次切页泄漏一张 64MB 位图 (堆上的大块)
//   component—— 每次切页新建一个 QQmlComponent 且不释放 (QML 组件缓存膨胀)
//   object   —— 每次切页实例化一个页面对象但不销毁 (QML 对象树泄漏)
//   window   —— 每次切页新建一个自带私有引擎的 QQuickView (每页一个引擎)
//
// 盲测模式 (--leak-random <seed>):
//   泄漏签名和量级不再由命令行指定, 而是���随机种子在进程内派生;
//   真值写到 --ground-truth-out 指定的独立文件, 工具链 (memtrack /
//   analyze_alloc_trace.py) 不得读取该文件 —— 这样"工具能不能在不知道答案的
//   前提下把泄漏找出来"才是可验证的, 而不是复核已知答案。
//
// 用法: engine.load("qrc:/src/multipage/qml/Main.qml"), 然后调用 navigate(page)
// ---------------------------------------------------------------------------

#include <QImage>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QStringList>
#include <QTimer>
#include <QUrl>
#include <QVector>

class QQuickItem;
class QQuickView;
class QQuickWindow;

class MultiPageApp : public QObject
{
    Q_OBJECT

public:
    struct Options
    {
        QStringList script;             // 页面访问序列, 例如 "home,list,gallery,home"
        int intervalMs = 400;           // 每一步之间的间隔
        QString leakMode = QStringLiteral("none");
        int leakRounds = 0;             // 每一步都制造一次泄漏
        QString reportPath;
        int warmupMs = 300;

        // ---- 盲测模式 ----
        int randomSeed = -1;            // >= 0 表示启用盲测: 签名与量级由种子派生
        QString groundTruthPath;        // 真值输出路径 (工具链不可见)
    };

    // 随机派生出来的泄漏计划。派生过程是确定性的: 同一个 seed 永远得到同一个计划,
    // 这样事后可以用 seed 复现, 但工具链在运行过程中拿不到它。
    struct LeakPlan
    {
        QString signature;              // image / component / object / window
        int paramA = 0;                 // image: 宽; component: 元素个数; object/window: 每轮实例数
        int paramB = 0;                 // image: 高
        qint64 deterministicBytes = 0;  // 可精确算出的注入字节数 (0 = 不可预知)
    };

    explicit MultiPageApp(QQmlEngine *engine, QObject *parent = nullptr);
    ~MultiPageApp() override;

    void setOptions(const Options &options);
    Options options() const { return m_options; }

    // 由 QML 调用: 把 StackView 和根窗口交给 C++ 驱动导航
    Q_INVOKABLE void attach(QObject *stack, QObject *window);
    // 切换到某个页面
    Q_INVOKABLE void navigate(const QString &pageName);
    // 立即执行整个脚本 (由定时器驱动)
    void startScript();

signals:
    void stepFinished(const QString &page, int index);
    void scriptFinished();

private:
    void runNextStep();
    void sampleMemory(const QString &label);
    void applyLeak();
    QUrl pageUrl(const QString &pageName) const;
    QQmlComponent *componentFor(const QString &pageName);
    void writeReport();
    void writeGroundTruth();

    // 盲测辅助
    LeakPlan deriveLeakPlan(int seed) const;
    QString effectiveSignature() const;

    QQmlEngine *m_engine = nullptr;
    QObject *m_stack = nullptr;
    QQuickWindow *m_window = nullptr;
    Options m_options;

    int m_step = 0;
    QVector<QPair<QString, QJsonObject>> m_samples;

    // 故意泄漏的容器 (真实项目里这些是"找不到释放点"的对象)
    QList<QImage *> m_leakedImages;
    QList<QQmlComponent *> m_leakedComponents;
    QList<QObject *> m_leakedObjects;
    QList<QQuickView *> m_leakedViews;

    QStringList m_componentCache;      // 正常模式下缓存组件 (正确的做法)
    QTimer m_timer;
    bool m_finished = false;

    // 盲测状态
    bool m_blind = false;
    LeakPlan m_leakPlan;
};
