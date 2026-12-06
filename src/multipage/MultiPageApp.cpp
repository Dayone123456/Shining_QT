#include "MultiPageApp.h"

#include "MemoryProbe.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickView>
#include <QQuickWindow>
#include <QTextStream>

namespace {

QString pageFileName(const QString &pageName)
{
    static const QHash<QString, QString> kMap = {
        {QStringLiteral("home"), QStringLiteral("PageHome.qml")},
        {QStringLiteral("list"), QStringLiteral("PageList.qml")},
        {QStringLiteral("gallery"), QStringLiteral("PageGallery.qml")},
        {QStringLiteral("heavy"), QStringLiteral("PageHeavy.qml")},
    };
    return kMap.value(pageName, QStringLiteral("PageHome.qml"));
}

// 造一段"很重"的 QML 组件: 编译后会把数组留在引擎的组件缓存里。
// 注意: 这里用的是字面量数组, 编译期会变成"常量池里的一个数组",
// 整个组件只有一份 —— 所以它适合当"组件泄漏"(component 签名)。
QString generateHeavyComponent(int index, int count)
{
    QString text = QStringLiteral("import QtQuick\nItem {\n    property int tag: %1\n    property var payload: [")
                   .arg(index);
    text.reserve(text.size() + count * 10);
    for (int i = 0; i < count; ++i) {
        text += QStringLiteral("%1,").arg(static_cast<double>(i) * 1.5);
    }
    text += QStringLiteral("]\n}\n");
    return text;
}

// 造一段"运行时才求值"的 QML: payload 由 JS 函数在对象实例化时现场构造,
// 因此每个实例都会持有一份自己的大数组 —— 这是"对象泄漏"(object 签名)。
// 如果写成字面量数组, V4 会把它折进编译产物的常量池, 所有实例共享一份,
// 就不构成"每实例增长"的泄漏了。
QString generateInstanceComponent(int index, int count)
{
    return QStringLiteral(
               "import QtQuick\n"
               "Item {\n"
               "    property int tag: %1\n"
               "    property var payload: buildPayload()\n"
               "    function buildPayload() {\n"
               "        var a = [];\n"
               "        for (var i = 0; i < %2; ++i) a[i] = i * 1.5;\n"
               "        return a;\n"
               "    }\n"
               "}\n")
        .arg(index)
        .arg(count);
}

// 窗口模式的内容: 每个窗口一份独立编译的轻量场景 (窗口 + 场景图 + 若干 Item)。
QString generateViewContent(int index, int items)
{
    return QStringLiteral(
               "import QtQuick\n"
               "import QtQuick.Controls\n"
               "Item {\n"
               "    width: 320; height: 240\n"
               "    property int tag: %1\n"
               "    Rectangle { anchors.fill: parent; color: \"#1b2430\" }\n"
               "    Text { x: 10; y: 10; text: \"leak view %1\"; color: \"white\" }\n"
               "    Repeater { model: %2; Item { } }\n"
               "}\n")
        .arg(index)
        .arg(items);
}

} // namespace

MultiPageApp::MultiPageApp(QQmlEngine *engine, QObject *parent)
    : QObject(parent)
    , m_engine(engine)
{
    connect(&m_timer, &QTimer::timeout, this, &MultiPageApp::runNextStep);
}

MultiPageApp::~MultiPageApp()
{
    // 故意不清理泄漏容器 —— 它们就是被测对象
    m_leakedViews.clear();
}

void MultiPageApp::setOptions(const Options &options)
{
    m_options = options;
    m_blind = (m_options.randomSeed >= 0);
    if (m_blind)
        m_leakPlan = deriveLeakPlan(m_options.randomSeed);
}

QUrl MultiPageApp::pageUrl(const QString &pageName) const
{
    return QUrl(QStringLiteral("qrc:/src/multipage/qml/") + pageFileName(pageName));
}

void MultiPageApp::attach(QObject *stack, QObject *window)
{
    m_stack = stack;
    m_window = qobject_cast<QQuickWindow *>(window);
}

QString MultiPageApp::effectiveSignature() const
{
    return m_blind ? m_leakPlan.signature : m_options.leakMode;
}

QQmlComponent *MultiPageApp::componentFor(const QString &pageName)
{
    // 正常做法: 组件只编译一次并复用
    if (effectiveSignature() != QLatin1String("component")) {
        for (QQmlComponent *c : m_leakedComponents) {
            if (c->url().fileName() == pageFileName(pageName))
                return c;
        }
    }
    QQmlComponent *comp = new QQmlComponent(m_engine, pageUrl(pageName), this);
    m_componentCache << pageName;
    return comp;
}

// 随机派生泄漏计划。
// 用的是自带的确定性 LCG (不是 QRandomGenerator), 这样同一个 seed 在任何
// 机器、任何 Qt 版本上都得到同一个计划 —— 盲测必须可复现, 否则事后无法核对。
MultiPageApp::LeakPlan MultiPageApp::deriveLeakPlan(int seed) const
{
    // 用 splitmix64 做混合: 纯 LCG 的低位周期很短, 连续种子会落成
    // "种子 mod 4 = 签名" 这种可被质疑的规律; 混合之后相邻种子的签名
    // 才是真正打散的。仍然是确定性的 —— 同一个 seed 永远得到同一个计划。
    quint64 state = static_cast<quint64>(static_cast<quint32>(seed));
    const auto next = [&state]() -> int {
        state += 0x9E3779B97F4A7C15ull;
        quint64 z = state;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        z = z ^ (z >> 31);
        return static_cast<int>((z >> 33) & 0x7FFFFFFFull);
    };
    const auto pick = [&next](int lo, int hi) { return lo + next() % (hi - lo + 1); };

    static const int kSizes[] = {2048, 2560, 3072, 4096};

    LeakPlan plan;
    switch (pick(0, 3)) {
    case 0:
        plan.signature = QStringLiteral("image");
        plan.paramA = kSizes[next() % 4];   // 宽
        plan.paramB = kSizes[next() % 4];   // 高
        break;
    case 1:
        plan.signature = QStringLiteral("component");
        plan.paramA = pick(60000, 150000); // 源码里字面量数组的元素个数
        break;
    case 2:
        plan.signature = QStringLiteral("object");
        plan.paramA = pick(2, 12);          // 每轮实例化几个对象
        plan.paramB = pick(40000, 60000);   // 每个实例持有的大数组长度
        break;
    default:
        plan.signature = QStringLiteral("window");
        plan.paramA = pick(1, 3);          // 每轮开几个窗口
        plan.paramB = pick(100, 400);       // 每个窗口里放多少个 Item
        break;
    }
    return plan;
}

void MultiPageApp::navigate(const QString &pageName)
{
    if (!m_stack) {
        qWarning("[multipage] StackView 还没接上");
        return;
    }
    // StackView 的 QML 接口只暴露 JS 可调用的 push(url) / replace(url) 重载,
    // C++ 侧 invokeMethod("push", Q_ARG(QObject*, item)) 匹配不到任何重载,
    // QML 引擎会报 "No such method StackView::push(QObject *)" 然后什么都不做。
    // 所以统一走 Main.qml 里声明的 navigate() 函数, 用 replace() 让旧页被销毁。
    const QVariant arg = QVariant::fromValue(pageUrl(pageName));
    if (!QMetaObject::invokeMethod(m_window, "navigate", Q_ARG(QVariant, arg))) {
        qWarning("[multipage] navigate(%s) 调用失败", qPrintable(pageName));
    }

    if (m_window)
        m_window->grabWindow();   // 触发一次真实渲染, 让场景图资源落地
}

void MultiPageApp::applyLeak()
{
    const QString signature = effectiveSignature();
    if (signature == QLatin1String("image")) {
        // 每次泄漏一张 ARGB32 位图 = 宽 * 高 * 4 字节
        const int w = m_blind ? m_leakPlan.paramA : 4096;
        const int h = m_blind ? m_leakPlan.paramB : 4096;
        QImage *img = new QImage(w, h, QImage::Format_ARGB32);
        img->fill(Qt::darkBlue);
        m_leakedImages.append(img);
    } else if (signature == QLatin1String("component")) {
        // 每次新建一个重组件并且永不释放 -> 引擎组件缓存膨胀
        const int count = m_blind ? m_leakPlan.paramA : 20000;
        QQmlComponent *comp = new QQmlComponent(m_engine);
        comp->setData(generateHeavyComponent(m_step, count).toUtf8(), QUrl());
        m_leakedComponents.append(comp);
    } else if (signature == QLatin1String("object")) {
        if (m_blind) {
            // 盲测: 组件编译一次, 但每轮实例化若干个对象, 每个对象持有自己
            // 的一份大数组, 对象不销毁 -> 每实例增长。
            QQmlComponent *comp = new QQmlComponent(m_engine);
            comp->setData(generateInstanceComponent(m_step, m_leakPlan.paramB).toUtf8(), QUrl());
            for (int i = 0; i < m_leakPlan.paramA; ++i) {
                QObject *obj = comp->create();
                if (obj)
                    m_leakedObjects.append(obj);
            }
        } else {
            // 每次实例化一个页面对象但不显示 -> QML 对象树泄漏
            QQmlComponent *comp = new QQmlComponent(m_engine, pageUrl(QStringLiteral("heavy")), this);
            QObject *obj = comp->create();
            if (obj)
                m_leakedObjects.append(obj);
        }
    } else if (signature == QLatin1String("window")) {
        const int count = m_blind ? m_leakPlan.paramA : 1;
        const int items = m_blind ? m_leakPlan.paramB : 200;
        for (int i = 0; i < count; ++i) {
            // 每个窗口一份独立编译的内容: 保证每个窗口都真的付出"编译 + 建场景图"
            // 的代价, 而不是复用引擎里已经编译好的缓存。
            QQmlComponent *content = new QQmlComponent(m_engine);
            const QUrl contentUrl(QStringLiteral("qrc:/src/multipage/qml/PageHeavy.qml"));
            content->setData(generateViewContent(m_step * 100 + i, items).toUtf8(), contentUrl);
            QObject *item = content->create();
            if (!item)
                continue;
            QQuickView *view = new QQuickView(m_engine, nullptr);
            view->setContent(contentUrl, content, item);
            view->resize(320, 240);
            // 必须 show() 一次: 不显示的窗口不会建立场景图, 也就没有"常驻资源",
            // 那样窗口泄漏在分配记录里几乎看不见 (实测: 只 grabWindow 时窗口
            // 的常驻分配低于 16 KB 阈值, 工具根本抓不到)。
            view->show();
            view->grabWindow();
            m_leakedViews.append(view);
        }
    }
}

void MultiPageApp::sampleMemory(const QString &label)
{
    const mem::Snapshot snap = mem::Probe::take(label, false);
    QJsonObject obj;
    obj["label"] = label;
    obj["time"] = snap.time.toString(Qt::ISODate);
    obj["commit"] = static_cast<qint64>(snap.privateUsage);
    obj["workingSet"] = static_cast<qint64>(snap.workingSet);
    obj["virtual"] = static_cast<qint64>(snap.virtualTotal);
    obj["privateCommit"] = static_cast<qint64>(snap.privateCommit);
    obj["imageCommit"] = static_cast<qint64>(snap.imageCommit);
    obj["mappedCommit"] = static_cast<qint64>(snap.mappedCommit);
    obj["reserved"] = static_cast<qint64>(snap.reservedTotal);
    obj["regions"] = static_cast<qint64>(snap.regionCount);
    obj["handles"] = static_cast<qint64>(snap.handleCount);
    obj["threads"] = static_cast<qint64>(snap.threadCount);
    m_samples.append({label, obj});

    QTextStream out(stdout);
    out << "[multipage][" << label << "]"
        << " commit=" << mem::Probe::formatBytes(snap.privateUsage)
        << " ws=" << mem::Probe::formatBytes(snap.workingSet)
        << " virt=" << mem::Probe::formatBytes(snap.virtualTotal)
        << " private=" << mem::Probe::formatBytes(snap.privateCommit)
        << " regions=" << snap.regionCount
        << Qt::endl;
}

void MultiPageApp::runNextStep()
{
    if (m_step >= m_options.script.size()) {
        m_timer.stop();
        if (!m_finished) {
            m_finished = true;
            sampleMemory(QStringLiteral("final"));
            writeGroundTruth();
            writeReport();
            emit scriptFinished();
        }
        return;
    }

    const QString page = m_options.script.at(m_step);
    sampleMemory(QStringLiteral("before:") + page);
    navigate(page);
    applyLeak();
    sampleMemory(QStringLiteral("after:") + page);

    ++m_step;
    emit stepFinished(page, m_step);
}

void MultiPageApp::startScript()
{
    if (m_options.script.isEmpty())
        m_options.script = QStringList{QStringLiteral("home"), QStringLiteral("list"),
                                      QStringLiteral("gallery"), QStringLiteral("home")};
    sampleMemory(QStringLiteral("baseline"));
    m_timer.start(m_options.intervalMs);
}

// 真值文件: 只在盲测模式下写。里面是"注入了什么", 而工具链
// (memtrack / analyze_alloc_trace.py) 只看分配记录, 不看这个文件。
void MultiPageApp::writeGroundTruth()
{
    if (!m_blind || m_options.groundTruthPath.isEmpty())
        return;

    const int rounds = m_options.script.size();
    QJsonObject params;
    if (m_leakPlan.signature == QLatin1String("image")) {
        params["width"] = m_leakPlan.paramA;
        params["height"] = m_leakPlan.paramB;
    } else if (m_leakPlan.signature == QLatin1String("component")) {
        params["literalCount"] = m_leakPlan.paramA;
    } else if (m_leakPlan.signature == QLatin1String("object")) {
        params["instancesPerRound"] = m_leakPlan.paramA;
        params["arrayLength"] = m_leakPlan.paramB;
    } else {
        params["viewsPerRound"] = m_leakPlan.paramA;
        params["itemsPerView"] = m_leakPlan.paramB;
    }

    // image 签名的注入字节数可以精确算出来: 每轮 w * h * 4 字节, 共 rounds 轮。
    qint64 deterministic = 0;
    if (m_leakPlan.signature == QLatin1String("image")) {
        deterministic = static_cast<qint64>(rounds) * m_leakPlan.paramA * m_leakPlan.paramB * 4;
    }

    QJsonObject root;
    root["schema"] = QStringLiteral("multipage-blind/1");
    root["seed"] = m_options.randomSeed;
    root["signature"] = m_leakPlan.signature;
    root["params"] = params;
    root["rounds"] = rounds;
    root["script"] = QJsonArray::fromStringList(m_options.script);
    root["deterministicLeakBytes"] = deterministic;
    root["note"] = QStringLiteral(
        "真值文件。盲测期间 memtrack / analyze_alloc_trace.py 不得读取本文件; "
        "只有事后评分脚本可以读。");

    QFile file(m_options.groundTruthPath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        qWarning("[multipage] 无法写入真值文件 %s", qPrintable(m_options.groundTruthPath));
        return;
    }
    file.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    file.close();
    QTextStream out(stdout);
    out << "[multipage] 真值已写入 " << m_options.groundTruthPath << Qt::endl;
}

void MultiPageApp::writeReport()
{
    if (m_options.reportPath.isEmpty())
        return;
    QJsonArray arr;
    for (const auto &pair : m_samples)
        arr.append(pair.second);
    QJsonObject root;
    root["schema"] = QStringLiteral("multipage/1");
    // 盲测模式下必须脱敏: 报告是给工具链看的, 不能泄露签名。
    root["leakMode"] = m_blind ? QStringLiteral("<blinded>") : m_options.leakMode;
    root["script"] = QJsonArray::fromStringList(m_options.script);
    root["samples"] = arr;

    QFile file(m_options.reportPath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        qWarning("[multipage] 无法写入报告 %s", qPrintable(m_options.reportPath));
        return;
    }
    file.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    file.close();
    QTextStream out(stdout);
    out << "[multipage] 报告已写入 " << m_options.reportPath << Qt::endl;
}
