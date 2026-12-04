#include "scenarios.h"

#include "module_probe.h"
#include "plugin_loader.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFileInfo>
#include <QMetaObject>
#include <QObject>
#include <QProcess>
#include <QThread>
#include <QWidget>

#include <memory>

namespace uitest {
namespace {

// =============================================================================
//  基础设施
// =============================================================================

/// 宿主侧的"活插件对象"计数器, 由插件通过 LiveCountCallback 回写
struct LiveCounter
{
    int count = 0;
};

void hostLiveCallback(void* ctx, int delta)
{
    if (auto* counter = static_cast<LiveCounter*>(ctx)) {
        counter->count += delta;
    }
}

/// 跨模块信号接收端
class HostReceiver : public QObject
{
    Q_OBJECT
public:
    int tickCount = 0;
    int lastTick  = 0;

public slots:
    void onTicked(int count)
    {
        ++tickCount;
        lastTick = count;
    }
};

Check makeCheck(const QString& name, bool passed, const QString& detail = QString())
{
    Check c;
    c.name   = name;
    c.passed = passed;
    c.detail = detail;
    return c;
}

/// 跑一小会儿事件循环, 让插件里的定时器 / 工作线程真的动起来
void pumpEvents(int ms)
{
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < ms) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        QThread::msleep(5);
    }
}

/// 宿主容器 + 两个插件加载器的组合
///
/// 注意: 容器是一个不带布局的普通 QWidget, 插件 UI 用 setGeometry 摆放。
/// 这是刻意为之 —— 如果宿主把插件 UI 塞进 QLayout / QStackedWidget,
/// 布局项会持有插件对象的引用, 跨模块销毁时容易留下悬垂项。
class DualFixture
{
public:
    DualFixture(const QString& pluginDir, LiveCounter* counter)
        : m_counter(counter)
    {
        m_loaderA = std::make_unique<PluginLoader>(pluginDir + QStringLiteral("/ui_plugin_a.dll"));
        m_loaderB = std::make_unique<PluginLoader>(pluginDir + QStringLiteral("/ui_plugin_b.dll"));
    }

    ~DualFixture() { teardown(); }

    bool loadAll(QString* error)
    {
        if (!m_loaderA->load(error)) {
            return false;
        }
        if (!m_loaderB->load(error)) {
            m_loaderA->unload();
            return false;
        }
        m_loaderA->plugin()->setLiveCountCallback(&hostLiveCallback, m_counter);
        m_loaderB->plugin()->setLiveCountCallback(&hostLiveCallback, m_counter);
        return true;
    }

    bool createUi(QString* error)
    {
        m_container = new QWidget;
        m_container->resize(380, 300);
        m_uiA = m_loaderA->createUi(m_container);
        m_uiB = m_loaderB->createUi(m_container);
        if (!m_uiA || !m_uiB) {
            *error = QStringLiteral("创建插件 UI 失败");
            return false;
        }
        static_cast<QWidget*>(m_uiA)->setGeometry(0, 0, 380, 140);
        static_cast<QWidget*>(m_uiB)->setGeometry(0, 150, 380, 140);
        return true;
    }

    void destroyUi()
    {
        if (m_uiA) {
            m_loaderA->destroyUi(m_uiA);
            m_uiA = nullptr;
        }
        if (m_uiB) {
            m_loaderB->destroyUi(m_uiB);
            m_uiB = nullptr;
        }
    }

    bool unloadAll(QString* error)
    {
        bool ok = true;
        // 与加载顺序相反: 后加载的先卸载
        const PluginLoader::Outcome b = m_loaderB->unload();
        if (!b.ok) {
            *error = QStringLiteral("插件 B 卸载失败: %1").arg(b.message);
            ok = false;
        }
        const PluginLoader::Outcome a = m_loaderA->unload();
        if (!a.ok) {
            *error = QStringLiteral("插件 A 卸载失败: %1").arg(a.message);
            ok = false;
        }
        return ok;
    }

    void teardown()
    {
        destroyUi();
        delete m_container;
        m_container = nullptr;
        QString err;
        unloadAll(&err);
    }

    PluginLoader& loaderA() { return *m_loaderA; }
    PluginLoader& loaderB() { return *m_loaderB; }
    QWidget* container() { return m_container; }
    QWidget* uiA() { return static_cast<QWidget*>(m_uiA); }
    QWidget* uiB() { return static_cast<QWidget*>(m_uiB); }

private:
    LiveCounter*                m_counter = nullptr;
    std::unique_ptr<PluginLoader> m_loaderA;
    std::unique_ptr<PluginLoader> m_loaderB;
    QWidget*                    m_container = nullptr;
    void*                       m_uiA = nullptr;
    void*                       m_uiB = nullptr;
};

QString boolText(bool v)
{
    return v ? QStringLiteral("true") : QStringLiteral("false");
}

/// 指针转十六进制文本。
/// 注意: 不能直接 QString::arg(指针值, 指针值) —— QString 没有两个数字的
/// arg 重载, 第二个参数会被当成 fieldWidth, 于是 QString 想按指针值
/// (10^18 量级) 补零, 直接把进程卡死。
QString ptrText(const void* p)
{
    return QStringLiteral("0x")
        + QString::number(reinterpret_cast<quintptr>(p), 16);
}

// =============================================================================
//  场景 1: 两个插件同时加载 -> 使用 -> 销毁 -> 真正卸载
// =============================================================================
ScenarioResult scenarioLoadUseUnload(const ScenarioRunner::Context& ctx)
{
    ScenarioResult r;
    r.name  = QStringLiteral("load_use_unload");
    r.title = QStringLiteral("两个 UI 插件同时加载 -> 使用 -> 销毁 -> 真正卸载");

    LiveCounter counter;
    DualFixture fx(ctx.pluginDir, &counter);
    const int baselineModules = ModuleProbe::loadedModuleCount();

    QString err;
    r.checks.append(makeCheck(QStringLiteral("插件 A / B 加载成功"), fx.loadAll(&err), err));

    const bool aIn = ModuleProbe::isModuleLoaded(fx.loaderA().path());
    const bool bIn = ModuleProbe::isModuleLoaded(fx.loaderB().path());
    r.checks.append(makeCheck(QStringLiteral("加载后 DLL 出现在进程模块列表里"),
                              aIn && bIn,
                              QStringLiteral("A=%1 B=%2").arg(boolText(aIn)).arg(boolText(bIn))));

    fx.createUi(&err);
    r.checks.append(makeCheck(QStringLiteral("两个插件 UI 创建成功"),
                              fx.loaderA().liveUiCount() == 1 && fx.loaderB().liveUiCount() == 1,
                              QStringLiteral("A live=%1, B live=%2")
                                  .arg(fx.loaderA().liveUiCount())
                                  .arg(fx.loaderB().liveUiCount())));

    // 通过 Qt 属性系统确认拿到的是插件自己的界面 —— 宿主不需要共享插件的 moc 头文件
    const QString titleA = fx.uiA() ? fx.uiA()->property("windowTitle").toString() : QString();
    const QString titleB = fx.uiB() ? fx.uiB()->property("windowTitle").toString() : QString();
    r.checks.append(makeCheck(QStringLiteral("插件 UI 身份正确 (windowTitle)"),
                              titleA == QStringLiteral("UI 插件 A") && titleB == QStringLiteral("UI 插件 B"),
                              QStringLiteral("A='%1' B='%2'").arg(titleA).arg(titleB)));

    pumpEvents(200);
    r.checks.append(makeCheck(QStringLiteral("插件 B 的后台线程在运行"),
                              fx.loaderB().activeThreadCount() == 1,
                              QStringLiteral("activeThreadCount=%1").arg(fx.loaderB().activeThreadCount())));

    fx.destroyUi();
    r.checks.append(makeCheck(QStringLiteral("销毁 UI 后活对象数归零"),
                              fx.loaderA().liveUiCount() == 0
                                  && fx.loaderB().liveUiCount() == 0
                                  && fx.loaderA().pendingHandles() == 0
                                  && fx.loaderB().pendingHandles() == 0,
                              QStringLiteral("宿主统计活对象数=%1").arg(counter.count)));

    const bool unloaded = fx.unloadAll(&err);
    r.checks.append(makeCheck(QStringLiteral("卸载流程执行成功"), unloaded, err));

    const bool aGone = fx.loaderA().moduleGone();
    const bool bGone = fx.loaderB().moduleGone();
    r.checks.append(makeCheck(QStringLiteral("卸载后 DLL 从进程里消失 (真正卸载)"),
                              aGone && bGone,
                              QStringLiteral("A gone=%1, B gone=%2").arg(boolText(aGone)).arg(boolText(bGone))));

    const int afterModules = ModuleProbe::loadedModuleCount();
    r.checks.append(makeCheck(QStringLiteral("已加载模块数回到基线"),
                              afterModules == baselineModules,
                              QStringLiteral("基线=%1, 卸载后=%2").arg(baselineModules).arg(afterModules)));

    r.summary = QStringLiteral(
        "加载 -> 建 UI -> 跑事件循环 -> 销毁 UI -> 卸载, 全流程结束后两个 DLL 都已从进程模块列表里消失");
    return r;
}

// =============================================================================
//  场景 2: 守卫 —— 还有活 UI 时拒绝卸载
// =============================================================================
ScenarioResult scenarioGuardRefusesUnsafeUnload(const ScenarioRunner::Context& ctx)
{
    ScenarioResult r;
    r.name  = QStringLiteral("guard_refuses_unsafe_unload");
    r.title = QStringLiteral("还有活 UI / 活线程时, 加载器拒绝卸载");

    LiveCounter counter;
    DualFixture fx(ctx.pluginDir, &counter);

    QString err;
    fx.loadAll(&err);
    fx.createUi(&err);

    const PluginLoader::Outcome refused = fx.loaderA().unload();
    r.checks.append(makeCheck(QStringLiteral("带活 UI 卸载被拒绝"),
                              !refused.ok && refused.message.contains(QStringLiteral("UI")),
                              refused.message));

    const bool stillLoaded = ModuleProbe::isModuleLoaded(fx.loaderA().path());
    r.checks.append(makeCheck(QStringLiteral("被拒绝后 DLL 仍在进程里 (没被误卸载)"),
                              stillLoaded,
                              QStringLiteral("isModuleLoaded=%1").arg(boolText(stillLoaded))));

    fx.destroyUi();
    const PluginLoader::Outcome ok = fx.loaderA().unload();
    r.checks.append(makeCheck(QStringLiteral("清空 UI 后卸载成功"), ok.ok, ok.message));

    const bool gone = fx.loaderA().moduleGone();
    r.checks.append(makeCheck(QStringLiteral("卸载后 DLL 从进程里消失"), gone,
                              QStringLiteral("gone=%1").arg(boolText(gone))));

    r.summary = QStringLiteral(
        "守卫把'顺序错了必崩'变成了'顺序错了直接拒绝并给出原因', 这是保证最终效果的第一道闸门");
    return r;
}

// =============================================================================
//  场景 3: 反复加载 / 卸载, 观察是否泄漏
// =============================================================================
ScenarioResult scenarioRepeatCycle(const ScenarioRunner::Context& ctx)
{
    ScenarioResult r;
    r.name  = QStringLiteral("repeat_cycle_no_leak");
    r.title = QStringLiteral("反复加载 / 卸载 %1 轮, 检查模块残留与内存增长").arg(ctx.iterations);

    LiveCounter counter;
    bool allGone       = true;
    int  failedRound   = -1;
    QString firstError;

    const quint64 memBefore = ModuleProbe::privateBytes();

    for (int i = 0; i < ctx.iterations; ++i) {
        DualFixture fx(ctx.pluginDir, &counter);
        QString err;
        if (!fx.loadAll(&err)) {
            allGone     = false;
            failedRound = i;
            firstError  = err;
            break;
        }
        fx.createUi(&err);
        pumpEvents(30);
        fx.destroyUi();
        fx.unloadAll(&err);

        if (!fx.loaderA().moduleGone() || !fx.loaderB().moduleGone()) {
            allGone     = false;
            failedRound = i;
            firstError  = QStringLiteral("第 %1 轮卸载后模块仍然在进程里").arg(i);
            break;
        }
    }

    const quint64 memAfter = ModuleProbe::privateBytes();
    const qint64   memDelta = static_cast<qint64>(memAfter) - static_cast<qint64>(memBefore);

    r.checks.append(makeCheck(QStringLiteral("每一轮加载/卸载后 DLL 都真正消失"),
                              allGone,
                              failedRound >= 0 ? firstError
                                               : QStringLiteral("共 %1 轮全部通过").arg(ctx.iterations)));
    r.checks.append(makeCheck(QStringLiteral("宿主统计的活插件对象数为 0"),
                              counter.count == 0,
                              QStringLiteral("count=%1").arg(counter.count)));
    r.checks.append(makeCheck(QStringLiteral("私有内存增长在阈值内 (< 16 MB)"),
                              memDelta < 16 * 1024 * 1024,
                              QStringLiteral("变化 %1 KB").arg(memDelta / 1024)));

    r.summary = QStringLiteral("重复 %1 轮后模块全部消失、活对象数为 0, 私有内存没有持续增长")
                    .arg(ctx.iterations);
    return r;
}

// =============================================================================
//  场景 4: 宿主与插件必须共用同一份 Qt
// =============================================================================
ScenarioResult scenarioSingleQtInstance(const ScenarioRunner::Context& ctx)
{
    ScenarioResult r;
    r.name  = QStringLiteral("single_qt_instance");
    r.title = QStringLiteral("宿主与插件共用同一份 Qt DLL (避免双 Qt 实例冲突)");

    LiveCounter counter;
    DualFixture fx(ctx.pluginDir, &counter);

    QString err;
    fx.loadAll(&err);

    const void* hostCore    = ModuleProbe::namedModuleBase(QStringLiteral("Qt6Core.dll"));
    const void* hostWidgets = ModuleProbe::namedModuleBase(QStringLiteral("Qt6Widgets.dll"));
    const void* aCore       = fx.loaderA().plugin()->qtCoreModuleBase();
    const void* aWidgets    = fx.loaderA().plugin()->qtWidgetsModuleBase();
    const void* bCore       = fx.loaderB().plugin()->qtCoreModuleBase();
    const void* bWidgets    = fx.loaderB().plugin()->qtWidgetsModuleBase();

    r.checks.append(makeCheck(QStringLiteral("插件 A 与宿主共用同一个 Qt6Core"),
                              hostCore && hostCore == aCore,
                              QStringLiteral("host=%1 plugin=%2")
                                  .arg(ptrText(hostCore))
                                  .arg(ptrText(aCore))));
    r.checks.append(makeCheck(QStringLiteral("插件 A 与宿主共用同一个 Qt6Widgets"),
                              hostWidgets && hostWidgets == aWidgets,
                              QStringLiteral("host=%1 plugin=%2")
                                  .arg(ptrText(hostWidgets))
                                  .arg(ptrText(aWidgets))));
    r.checks.append(makeCheck(QStringLiteral("插件 B 与宿主共用同一个 Qt6Core"),
                              hostCore && hostCore == bCore,
                              QStringLiteral("host=%1 plugin=%2")
                                  .arg(ptrText(hostCore))
                                  .arg(ptrText(bCore))));
    r.checks.append(makeCheck(QStringLiteral("插件 B 与宿主共用同一个 Qt6Widgets"),
                              hostWidgets && hostWidgets == bWidgets,
                              QStringLiteral("host=%1 plugin=%2")
                                  .arg(ptrText(hostWidgets))
                                  .arg(ptrText(bWidgets))));

    fx.unloadAll(&err);
    const void* widgetsAfter = ModuleProbe::namedModuleBase(QStringLiteral("Qt6Widgets.dll"));
    r.checks.append(makeCheck(QStringLiteral("卸载插件后宿主自己的 Qt 依然在"),
                              widgetsAfter != nullptr,
                              QStringLiteral("Qt6Widgets=%1").arg(ptrText(widgetsAfter))));

    r.summary = QStringLiteral(
        "两个插件都必须是链接宿主同一份 Qt6Core/Qt6Widgets; 如果插件目录里自带一份 Qt, "
        "就会出现两套 QObject 元对象系统, 跨模块的信号槽与类型转换会直接失效甚至崩溃");
    return r;
}

// =============================================================================
//  场景 5: 后台线程必须先停再卸载
// =============================================================================
ScenarioResult scenarioThreadCleanup(const ScenarioRunner::Context& ctx)
{
    ScenarioResult r;
    r.name  = QStringLiteral("thread_cleanup_before_unload");
    r.title = QStringLiteral("插件内部的后台线程必须在卸载前停掉");

    LiveCounter counter;
    DualFixture fx(ctx.pluginDir, &counter);

    QString err;
    fx.loadAll(&err);
    fx.createUi(&err);
    pumpEvents(150);

    const int threadsBefore = fx.loaderB().activeThreadCount();
    r.checks.append(makeCheck(QStringLiteral("插件 B 的工作线程已启动"), threadsBefore == 1,
                              QStringLiteral("activeThreadCount=%1").arg(threadsBefore)));

    fx.loaderB().plugin()->shutdown();
    const int threadsAfter = fx.loaderB().activeThreadCount();
    r.checks.append(makeCheck(QStringLiteral("shutdown() 之后线程已停止"), threadsAfter == 0,
                              QStringLiteral("activeThreadCount=%1").arg(threadsAfter)));

    fx.destroyUi();
    const PluginLoader::Outcome ok = fx.loaderB().unload();
    r.checks.append(makeCheck(QStringLiteral("线程停止后卸载成功"), ok.ok, ok.message));

    const bool gone = fx.loaderB().moduleGone();
    r.checks.append(makeCheck(QStringLiteral("卸载后 DLL 从进程里消失"), gone,
                              QStringLiteral("gone=%1").arg(boolText(gone))));

    r.summary = QStringLiteral("线程代码段在 DLL 里, 线程没停就 FreeLibrary 等于把下一条指令扔进已释放内存");
    return r;
}

// =============================================================================
//  场景 6: 跨模块信号
// =============================================================================
ScenarioResult scenarioCrossModuleSignal(const ScenarioRunner::Context& ctx)
{
    ScenarioResult r;
    r.name  = QStringLiteral("cross_module_signal");
    r.title = QStringLiteral("宿主订阅插件信号, 卸载后不再有回调");

    LiveCounter counter;
    DualFixture fx(ctx.pluginDir, &counter);

    QString err;
    fx.loadAll(&err);
    fx.createUi(&err);

    HostReceiver receiver;
    // 字符串形式的 connect: 宿主不共享插件的 moc 头文件也能订阅
    const bool connected = QObject::connect(fx.uiA(), SIGNAL(ticked(int)), &receiver, SLOT(onTicked(int)));

    pumpEvents(300);
    r.checks.append(makeCheck(QStringLiteral("宿主成功连接插件信号"), connected));
    r.checks.append(makeCheck(QStringLiteral("插件定时器信号确实送达宿主"),
                              receiver.tickCount > 0,
                              QStringLiteral("收到 %1 次, last=%2").arg(receiver.tickCount).arg(receiver.lastTick)));

    fx.destroyUi();
    const int afterDestroy = receiver.tickCount;
    pumpEvents(150);
    r.checks.append(makeCheck(QStringLiteral("插件 UI 销毁后不再收到信号 (连接自动断开)"),
                              receiver.tickCount == afterDestroy,
                              QStringLiteral("销毁前=%1 销毁后=%2").arg(afterDestroy).arg(receiver.tickCount)));

    fx.unloadAll(&err);
    pumpEvents(100);
    r.checks.append(makeCheck(QStringLiteral("卸载后继续跑事件循环不崩溃"), true,
                              QStringLiteral("卸载后收到 %1 次额外回调")
                                  .arg(receiver.tickCount - afterDestroy)));

    r.summary = QStringLiteral(
        "信号连接由发送方 (插件 UI) 的生命周期兜底: UI 销毁时连接自动断开, 所以卸载顺序里 "
        "'先销毁 UI, 后卸载 DLL' 同样是硬约束");
    return r;
}

// =============================================================================
//  场景 7: 重复卸载必须安全
// =============================================================================
ScenarioResult scenarioDoubleUnload(const ScenarioRunner::Context& ctx)
{
    ScenarioResult r;
    r.name  = QStringLiteral("double_unload_safe");
    r.title = QStringLiteral("重复卸载 / 未加载就卸载都必须安全失败");

    LiveCounter counter;
    DualFixture fx(ctx.pluginDir, &counter);

    QString err;
    fx.loadAll(&err);
    fx.createUi(&err);
    fx.destroyUi();

    const PluginLoader::Outcome first = fx.loaderA().unload();
    r.checks.append(makeCheck(QStringLiteral("第一次卸载成功"), first.ok, first.message));

    const PluginLoader::Outcome second = fx.loaderA().unload();
    r.checks.append(makeCheck(QStringLiteral("第二次卸载安全失败"),
                              !second.ok && second.message.contains(QStringLiteral("未加载")),
                              second.message));

    r.summary = QStringLiteral("卸载失败必须返回原因而不是崩溃, 这样宿主才能把错误上报出来");
    return r;
}

// =============================================================================
//  场景 8: 对照实验 —— 错误顺序真的会崩
// =============================================================================
ScenarioResult scenarioBadOrderCrashes(const ScenarioRunner::Context& ctx)
{
    ScenarioResult r;
    r.name  = QStringLiteral("bad_order_demo_crashes");
    r.title = QStringLiteral("对照实验: 跳过销毁直接卸载 DLL, 宿主访问已失效的虚表会崩溃");

    const QString demoPath   = QCoreApplication::applicationDirPath()
                               + QStringLiteral("/bad_order_demo.exe");
    const QString pluginPath = ctx.pluginDir + QStringLiteral("/ui_plugin_a.dll");

    if (!QFileInfo::exists(demoPath)) {
        r.checks.append(makeCheck(QStringLiteral("对照实验程序存在"), false, demoPath));
        return r;
    }

    QProcess proc;
    proc.start(demoPath, QStringList() << pluginPath);
    const bool finished = proc.waitForFinished(30000);

    r.checks.append(makeCheck(QStringLiteral("对照实验程序按时结束"),
                              finished,
                              finished ? QStringLiteral("exitCode=%1").arg(proc.exitCode())
                                       : QStringLiteral("超时未结束")));

    const bool crashed = proc.exitStatus() == QProcess::CrashExit;
    r.checks.append(makeCheck(QStringLiteral("错误顺序导致访问冲突 (崩溃)"),
                              crashed,
                              QStringLiteral("exitStatus=%1 exitCode=0x%2")
                                  .arg(static_cast<int>(proc.exitStatus()))
                                  .arg(static_cast<uint>(proc.exitCode() & 0xFFFFFFFFu),
                                       8, 16, QLatin1Char('0'))));

    r.summary = QStringLiteral(
        "对照实验确认: 卸载顺序错了, delete 插件 UI 会跳进已经卸载的 DLL 代码段 (0xC0000005)。"
        "所以宿主端的卸载守卫是必需的, 不是防御性冗余");
    return r;
}

} // namespace

// =============================================================================
//  场景注册
// =============================================================================

QStringList ScenarioRunner::scenarioNames()
{
    return QStringList{
        QStringLiteral("load_use_unload"),
        QStringLiteral("guard_refuses_unsafe_unload"),
        QStringLiteral("repeat_cycle_no_leak"),
        QStringLiteral("single_qt_instance"),
        QStringLiteral("thread_cleanup_before_unload"),
        QStringLiteral("cross_module_signal"),
        QStringLiteral("double_unload_safe"),
        QStringLiteral("bad_order_demo_crashes"),
    };
}

ScenarioResult ScenarioRunner::run(const QString& name, const Context& ctx)
{
    QElapsedTimer timer;
    timer.start();

    ScenarioResult r;
    if (name == QStringLiteral("load_use_unload")) {
        r = scenarioLoadUseUnload(ctx);
    } else if (name == QStringLiteral("guard_refuses_unsafe_unload")) {
        r = scenarioGuardRefusesUnsafeUnload(ctx);
    } else if (name == QStringLiteral("repeat_cycle_no_leak")) {
        r = scenarioRepeatCycle(ctx);
    } else if (name == QStringLiteral("single_qt_instance")) {
        r = scenarioSingleQtInstance(ctx);
    } else if (name == QStringLiteral("thread_cleanup_before_unload")) {
        r = scenarioThreadCleanup(ctx);
    } else if (name == QStringLiteral("cross_module_signal")) {
        r = scenarioCrossModuleSignal(ctx);
    } else if (name == QStringLiteral("double_unload_safe")) {
        r = scenarioDoubleUnload(ctx);
    } else if (name == QStringLiteral("bad_order_demo_crashes")) {
        r = scenarioBadOrderCrashes(ctx);
    } else {
        r.name    = name;
        r.title   = QStringLiteral("未知场景");
        r.passed  = false;
        r.summary = QStringLiteral("没有名为 %1 的场景").arg(name);
    }

    r.durationMs = timer.elapsed();
    r.passed     = true;
    for (const Check& c : r.checks) {
        if (!c.passed) {
            r.passed = false;
            break;
        }
    }
    return r;
}

} // namespace uitest

#include "scenarios.moc"
