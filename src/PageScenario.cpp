#include "PageScenario.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QImage>
#include <QJSEngine>
#include <QPointer>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlError>
#include <QQuickItem>
#include <QQuickView>
#include <QQuickWindow>
#include <QTextStream>
#include <QThread>

namespace scenario {

// ---------------------------------------------------------------------------
// 名称映射
// ---------------------------------------------------------------------------
QString strategyKey(ReleaseStrategy s)
{
    switch (s) {
    case ReleaseStrategy::DeleteImmediate:            return QStringLiteral("delete_immediate");
    case ReleaseStrategy::DeleteLaterDeferred:        return QStringLiteral("delete_later_deferred");
    case ReleaseStrategy::ReleaseResourcesThenDelete: return QStringLiteral("release_resources_then_delete");
    case ReleaseStrategy::ReleaseResourcesDeferred:   return QStringLiteral("release_resources_deferred");
    case ReleaseStrategy::DeferredWithGc:             return QStringLiteral("deferred_with_gc");
    case ReleaseStrategy::DeferredWithGcAndTrim:      return QStringLiteral("deferred_with_gc_and_trim");
    }
    return QStringLiteral("unknown");
}

QString strategyName(ReleaseStrategy s)
{
    switch (s) {
    case ReleaseStrategy::DeleteImmediate:            return QStringLiteral("立即 delete");
    case ReleaseStrategy::DeleteLaterDeferred:        return QStringLiteral("deleteLater + DeferredDelete");
    case ReleaseStrategy::ReleaseResourcesThenDelete: return QStringLiteral("releaseResources + delete");
    case ReleaseStrategy::ReleaseResourcesDeferred:   return QStringLiteral("releaseResources + deleteLater");
    case ReleaseStrategy::DeferredWithGc:             return QStringLiteral("DeferredDelete + JS GC + 清组件缓存");
    case ReleaseStrategy::DeferredWithGcAndTrim:      return QStringLiteral("DeferredDelete + JS GC + 清缓存 + 工作集裁剪");
    }
    return QStringLiteral("未知");
}

QString strategyDescription(ReleaseStrategy s)
{
    switch (s) {
    case ReleaseStrategy::DeleteImmediate:
        return QStringLiteral("最直接的写法: 析构函数里 delete 页面对象。");
    case ReleaseStrategy::DeleteLaterDeferred:
        return QStringLiteral("deleteLater() 后用 sendPostedEvents(DeferredDelete) 立刻冲刷事件队列。");
    case ReleaseStrategy::ReleaseResourcesThenDelete:
        return QStringLiteral("先 releaseResources() 归还场景图/渲染资源, 再 delete 页面。");
    case ReleaseStrategy::ReleaseResourcesDeferred:
        return QStringLiteral("先 releaseResources(), 再走 deleteLater + DeferredDelete 流程。");
    case ReleaseStrategy::DeferredWithGc:
        return QStringLiteral("销毁后主动触发 JS 垃圾回收并裁剪 QML 组件缓存 (只对引擎常驻的场景有意义)。");
    case ReleaseStrategy::DeferredWithGcAndTrim:
        return QStringLiteral("在上一条基础上再调用 EmptyWorkingSet, 让 OS 立刻把物理页换出。");
    }
    return QString();
}

QVector<ReleaseStrategy> allStrategies()
{
    return {
        ReleaseStrategy::DeleteImmediate,
        ReleaseStrategy::DeleteLaterDeferred,
        ReleaseStrategy::ReleaseResourcesThenDelete,
        ReleaseStrategy::ReleaseResourcesDeferred,
        ReleaseStrategy::DeferredWithGc,
        ReleaseStrategy::DeferredWithGcAndTrim
    };
}

QString pageKindName(PageKind k)
{
    switch (k) {
    case PageKind::View:      return QStringLiteral("QQuickView 独立页面");
    case PageKind::Engine:    return QStringLiteral("常驻引擎 + QQmlComponent 页面");
    case PageKind::Component: return QStringLiteral("QQmlComponent 纯对象树 (无窗口)");
    }
    return QStringLiteral("未知");
}

QString pageKindKey(PageKind k)
{
    switch (k) {
    case PageKind::View:      return QStringLiteral("view");
    case PageKind::Engine:    return QStringLiteral("engine");
    case PageKind::Component: return QStringLiteral("component");
    }
    return QStringLiteral("unknown");
}

// ---------------------------------------------------------------------------
// 工具
// ---------------------------------------------------------------------------
namespace {

QTextStream &out()
{
    static QTextStream s(stdout);
    return s;
}

void settle(int ms)
{
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < ms) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        QThread::msleep(2);
    }
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

bool waitForFirstFrame(QQuickWindow *window, int timeoutMs = 5000)
{
    if (!window)
        return false;
    bool gotFrame = false;
    QMetaObject::Connection conn = QObject::connect(
        window, &QQuickWindow::frameSwapped, window, [&gotFrame]() { gotFrame = true; },
        Qt::QueuedConnection);
    window->update();
    QElapsedTimer timer;
    timer.start();
    while (!gotFrame && timer.elapsed() < timeoutMs) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        QThread::msleep(2);
    }
    QObject::disconnect(conn);
    return gotFrame;
}

} // namespace

// ---------------------------------------------------------------------------
// 页面夹具: 负责创建 / 渲染 / 释放一个 "QML 页面"
// ---------------------------------------------------------------------------
class PageHarness
{
public:
    // residentEngine: 场景级常驻引擎。engine / component 两种页面模型共用同一个引擎实例,
    // 模拟 QQmlApplicationEngine 常驻的应用架构; 传入 nullptr 时夹具会自己建一个并负责销毁。
    PageHarness(PageKind kind, const QUrl &url, QQmlEngine *residentEngine = nullptr,
                 bool headless = true)
        : m_kind(kind)
        , m_url(url)
        , m_engine(residentEngine)
        , m_ownsEngine(residentEngine == nullptr)
        , m_headless(headless)
    {
    }

    ~PageHarness()
    {
        release(ReleaseStrategy::DeleteImmediate);
    }

    bool create(mem::Snapshot *afterCtor, mem::Snapshot *afterCreate, QString *error, bool regions = false)
    {
        switch (m_kind) {
        case PageKind::View: {
            m_view = new QQuickView();
            m_view->setResizeMode(QQuickView::SizeRootObjectToView);
            m_view->resize(800, 600);
            if (afterCtor)
                *afterCtor = mem::Probe::take(QStringLiteral("afterCtor"));
            m_view->setSource(m_url);
            if (m_view->status() == QQuickView::Error) {
                if (error) {
                    const QList<QQmlError> errs = m_view->errors();
                    *error = errs.isEmpty()
                        ? QStringLiteral("QML 加载失败 (无详细错误)")
                        : QStringLiteral("QML 加载失败: %1").arg(errs.first().toString());
                }
                return false;
            }
            m_window = m_view;
            break;
        }
        case PageKind::Engine: {
            ensureEngine();
            // 容器 = 窗口。引擎是常驻的, 不算进本次页面创建的成本。
            m_window = new QQuickWindow();
            if (afterCtor)
                *afterCtor = mem::Probe::take(QStringLiteral("afterCtor"));
            m_component = new QQmlComponent(m_engine, m_url);
            if (m_component->isError()) {
                if (error)
                    *error = QStringLiteral("QML 组件编译失败: %1")
                                 .arg(m_component->errorString().trimmed());
                return false;
            }
            m_object = m_component->create();
            if (!m_object) {
                if (error)
                    *error = QStringLiteral("QML 组件实例化失败");
                return false;
            }
            // 把页面对象挂到窗口上, 引擎保持常驻。
            // 注意: Qt6 的 QQuickWindow 没有 setContent(), 只能通过 contentItem() 挂载。
            QQuickItem *item = qobject_cast<QQuickItem *>(m_object.data());
            if (item) {
                item->setParentItem(m_window->contentItem());
                item->setParent(m_window->contentItem()); // 窗口负责页面对象的生命周期
            }
            break;
        }
        case PageKind::Component: {
            ensureEngine();
            if (afterCtor)
                *afterCtor = mem::Probe::take(QStringLiteral("afterCtor"));
            m_component = new QQmlComponent(m_engine, m_url);
            if (m_component->isError()) {
                if (error)
                    *error = QStringLiteral("QML 组件编译失败: %1")
                                 .arg(m_component->errorString().trimmed());
                return false;
            }
            m_object = m_component->create();
            if (!m_object) {
                if (error)
                    *error = QStringLiteral("QML 组件实例化失败");
                return false;
            }
            break;
        }
        }
        if (afterCreate)
            *afterCreate = mem::Probe::take(QStringLiteral("afterCreate"), false, regions && m_kind == PageKind::Component);
        return true;
    }

    bool render(mem::Snapshot *readback = nullptr)
    {
        if (m_kind == PageKind::Component)
            return true; // 没有窗口就没有场景图
        if (!m_window)
            return false;
        m_window->resize(800, 600);
        if (m_headless) {
            // 离屏渲染: 不 show() 窗口, 用 grabWindow() 强制渲染一帧。
            // 窗口从不上屏, 测量时不会在桌面上反复闪;
            // 场景图、纹理、shader 的成本照样产生 (这正是要测的部分)。
            const QImage shot = m_window->grabWindow();
            if (readback && !shot.isNull())
                *readback = mem::Probe::take(QStringLiteral("readback"));
            return !shot.isNull();
        }
        m_window->show();
        return waitForFirstFrame(m_window);
    }

    void release(ReleaseStrategy s)
    {
        const bool wantResources = (s == ReleaseStrategy::ReleaseResourcesThenDelete
                                    || s == ReleaseStrategy::ReleaseResourcesDeferred);
        const bool wantGc = (s == ReleaseStrategy::DeferredWithGc
                             || s == ReleaseStrategy::DeferredWithGcAndTrim);
        const bool wantTrim = (s == ReleaseStrategy::DeferredWithGcAndTrim);

        // 1) 先归还场景图 / 渲染资源
        if (wantResources && m_window) {
            m_window->releaseResources();
            settle(50);
        }

        const bool immediate = s == ReleaseStrategy::DeleteImmediate
                            || s == ReleaseStrategy::ReleaseResourcesThenDelete;
        auto destroy = [immediate](QObject *object) {
            if (!object)
                return;
            if (immediate)
                delete object;
            else
                object->deleteLater();
        };
        if (m_object && (!m_window || m_object->parent() != m_window->contentItem()))
            destroy(m_object.data());
        destroy(m_window ? m_window : m_view);
        destroy(m_component);
        m_object = nullptr;
        m_view = nullptr;
        m_window = nullptr;
        m_component = nullptr;

        // 3) 冲刷事件队列
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QCoreApplication::processEvents(QEventLoop::AllEvents);

        // 4) JS 垃圾回收 + 裁剪 QML 组件缓存 (引擎常驻时才有意义)
        if (wantGc && m_engine) {
            m_engine->collectGarbage();
            m_engine->trimComponentCache();
        }

        // 5) 让 OS 立刻归还物理页
        if (wantTrim)
            mem::Probe::trimProcessWorkingSet();

        // 6) 引擎归属: 常驻引擎由场景级持有, 这里只销毁夹具自己创建的引擎。
        //    (常驻引擎不销毁正是 "engine" 场景要测的真实架构)
        if (m_ownsEngine && m_engine) {
            delete m_engine;
            m_engine = nullptr;
        }
    }

    QQmlEngine *engine() const { return m_engine; }

private:
    void ensureEngine()
    {
        if (!m_engine) {
            m_engine = new QQmlEngine();
            m_ownsEngine = true;
        }
    }

    PageKind m_kind;
    QUrl m_url;

    QQuickView *m_view = nullptr;
    QQuickWindow *m_window = nullptr;
    QQmlEngine *m_engine = nullptr;
    bool m_ownsEngine = false;
    bool m_headless = true;
    QQmlComponent *m_component = nullptr;
    QPointer<QObject> m_object;
};

// ---------------------------------------------------------------------------
// 主流程
// ---------------------------------------------------------------------------
QString inapplicableReason(PageKind kind, ReleaseStrategy strategy)
{
    if (kind == PageKind::View && (strategy == ReleaseStrategy::DeferredWithGc
                                   || strategy == ReleaseStrategy::DeferredWithGcAndTrim))
        return QStringLiteral("此模型没有常驻引擎");
    if (kind == PageKind::Component && (strategy == ReleaseStrategy::ReleaseResourcesThenDelete
                                        || strategy == ReleaseStrategy::ReleaseResourcesDeferred))
        return QStringLiteral("此模型没有窗口资源");
    return {};
}

RunReport run(const Options &opts)
{
    RunReport rep;
    rep.kind = opts.kind;
    rep.headless = opts.headless;
    rep.control = opts.control;
    rep.trimBaseline = opts.trimBaseline;
    rep.warmupCycles = opts.warmupCycles;
    rep.measureCycles = opts.measureCycles;
    rep.settleMs = opts.settleMs;
    rep.cycles.reserve(opts.measureCycles);
    rep.pageSource = opts.pageUrl.toString();
    rep.processStart = mem::Probe::take(QStringLiteral("processStart"));

    QElapsedTimer totalTimer;
    totalTimer.start();

    // ---- 常驻 QML 引擎 ----
    // engine / component 两种页面模型共用同一个 QQmlEngine 实例, 模拟
    // QQmlApplicationEngine 常驻的应用架构。这样"创建页面的成本"里不会混入
    // 引擎自身的固定成本, 也不会出现"每建一页就漏一个引擎"的假象。
    QQmlEngine *residentEngine = nullptr;
    if (opts.kind == PageKind::Engine || opts.kind == PageKind::Component) {
        residentEngine = new QQmlEngine();
    }

    // ---- 预热: 把一次性开销 (着色器编译、RHI 初始化等) 提前消化掉 ----
    for (int i = 0; i < opts.warmupCycles; ++i) {
        PageHarness h(opts.kind, opts.pageUrl, residentEngine, opts.headless);
        QString err;
        if (!h.create(nullptr, nullptr, &err)) {
            rep.qmlWarnings << QStringLiteral("预热失败: %1").arg(err);
            break;
        }
        if (!h.render()) {
            rep.qmlWarnings << QStringLiteral("预热渲染失败");
            break;
        }
        h.release(ReleaseStrategy::DeleteImmediate);
        settle(opts.settleMs);
    }

    // 预热之后, 引擎已经加载了 QML 模块, 这时采样得到的是"常驻引擎的固定成本"
    if (residentEngine) {
        settle(opts.settleMs);
        rep.residentEngine = mem::Probe::take(QStringLiteral("residentEngine"));
    }

    const ReleaseStrategy s = opts.strategy;
    auto measureStrategy = [&]() {
        StrategyResult r;
        r.strategy = s;
        r.key = strategyKey(s);
        r.name = strategyName(s);
        r.description = strategyDescription(s);

        r.note = inapplicableReason(opts.kind, s);
        if (!r.note.isEmpty()) {
            r.supported = false;
            rep.strategies.append(r);
            return;
        }
        if (opts.trimBaseline && !mem::Probe::trimProcessWorkingSet())
            rep.qmlWarnings << QStringLiteral("基线工作集裁剪失败");
        settle(50);
        r.base = mem::Probe::take(QStringLiteral("base"));

        PageHarness h(opts.kind, opts.pageUrl, residentEngine, opts.headless);
        QString err;
        if (opts.control) {
            r.afterCtor = mem::Probe::take(QStringLiteral("afterCtor"));
            r.afterCreate = mem::Probe::take(QStringLiteral("afterCreate"), false, opts.regions && opts.kind == PageKind::Component);
        } else if (!h.create(&r.afterCtor, &r.afterCreate, &err, opts.regions)) {
            r.supported = false;
            r.note = err;
            rep.measurementFailed = true;
            rep.qmlWarnings << QStringLiteral("[%1] %2").arg(r.key, err);
            rep.strategies.append(r);
            return;
        }

        if (opts.control && opts.headless && opts.kind != PageKind::Component)
            r.readback = mem::Probe::take(QStringLiteral("readback"));
        const bool rendered = opts.control || opts.kind == PageKind::Component || h.render(&r.readback);
        if (!rendered) {
            r.supported = false;
            r.note = QStringLiteral("首帧渲染超时, 该组合无法测量场景图开销");
            rep.measurementFailed = true;
            rep.qmlWarnings << QStringLiteral("[%1] %2").arg(r.key, r.note);
            rep.strategies.append(r);
            h.release(ReleaseStrategy::DeleteImmediate);
            return;
        }
        r.afterRender = opts.kind == PageKind::Component ? r.afterCreate
            : mem::Probe::take(QStringLiteral("afterRender"), false, opts.regions);

        h.release(s);
        settle(opts.settleMs);
        r.afterRelease = mem::Probe::take(QStringLiteral("afterRelease"), false, opts.regions);
        r.ctorCost = mem::Probe::diff(r.base, r.afterCtor);
        r.qmlCost = mem::Probe::diff(r.afterCtor, r.afterCreate);
        r.sgCost = mem::Probe::diff(r.afterCreate, r.afterRender);
        r.createCost = mem::Probe::diff(r.base, r.afterRender);
        r.returned = mem::Probe::diff(r.afterRelease, r.afterRender);
        r.residual = mem::Probe::diff(r.base, r.afterRelease);
        if (opts.regions)
            r.vanishedRegions = mem::Probe::countDisappearedRegions(r.afterRender, r.afterRelease);
        r.afterCreate.regions = {};
        r.afterRender.regions = {};
        r.afterRelease.regions = {};

        out() << "  [" << r.key << "] 创建=" << mem::Probe::formatDelta(r.createCost.workingSet)
              << " 工作集 / 归还=" << mem::Probe::formatDelta(r.returned.workingSet)
              << " / 残留=" << mem::Probe::formatDelta(r.residual.workingSet)
              << " | 提交量 创建=" << mem::Probe::formatDelta(r.createCost.privateUsage)
              << " 归还=" << mem::Probe::formatDelta(r.returned.privateUsage) << Qt::endl;

        rep.strategies.append(r);
    };
    measureStrategy();

    // ---- 循环测试: 反复创建/销毁, 看有没有累积泄漏 ----
    if (rep.strategies.first().supported) {
        const QString key = strategyKey(s);
        for (int i = 0; i < opts.measureCycles; ++i) {
            CycleResult c;
            c.index = i;
            c.strategyKey = key;
            if (opts.trimBaseline && !mem::Probe::trimProcessWorkingSet())
                rep.qmlWarnings << QStringLiteral("循环基线工作集裁剪失败");
            settle(50);
            c.base = mem::Probe::take(QStringLiteral("cycle-base"));
            {
                PageHarness h(opts.kind, opts.pageUrl, residentEngine, opts.headless);
                QString err;
                if (!opts.control && !h.create(nullptr, nullptr, &err)) {
                    rep.measurementFailed = true;
                    rep.qmlWarnings << QStringLiteral("循环测试失败: %1").arg(err);
                    break;
                }
                if (opts.kind != PageKind::Component && !opts.control && !h.render()) {
                    rep.measurementFailed = true;
                    rep.qmlWarnings << QStringLiteral("循环测试: 首帧渲染超时");
                    break;
                }
                c.afterRender = mem::Probe::take(opts.kind == PageKind::Component ? QStringLiteral("cycle-create") : QStringLiteral("cycle-render"));
                h.release(s);
                settle(opts.settleMs);
                c.afterRelease = mem::Probe::take(QStringLiteral("cycle-release"));
            }
            c.createCost = mem::Probe::diff(c.base, c.afterRender);
            c.residual = mem::Probe::diff(c.base, c.afterRelease);
            rep.cycles.append(c);
        }
    }

    // 销毁常驻引擎后再采样进程末状态: 这样进程级增量反映的是"完整清理后还剩多少",
    // 进程级残留还包含分配器、框架缓存和采样开销，须结合空操作对照解释。
    if (residentEngine) {
        delete residentEngine;
        residentEngine = nullptr;
        settle(opts.settleMs);
    }

    rep.processEnd = mem::Probe::take(QStringLiteral("processEnd"));
    if (rep.strategies.first().supported) {
        auto &result = rep.strategies.first();
        result.afterReleaseTrimmed = mem::Probe::take(QStringLiteral("postRunTrim"), true);
        const auto &snap = result.afterReleaseTrimmed;
        if (snap.trimmed)
            result.reclaimable.workingSet = qint64(snap.workingSetTrimmed) - qint64(snap.workingSet);
    }
    rep.durationMs = totalTimer.elapsed();
    return rep;
}

} // namespace scenario
