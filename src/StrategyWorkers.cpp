#include "StrategyWorkers.h"
#include "PageScenario.h"

#include <QCoreApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QTextStream>

namespace {
bool save(const QString &path, const QByteArray &data)
{
    if (path.isEmpty())
        return true;
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size() && file.commit();
}
}

int runStrategyWorkers(QStringList arguments, const QString &jsonPath, const QString &markdownPath,
                       bool controlOnly, scenario::PageKind kind, int timeoutMs)
{
    QTemporaryDir temp;
    if (!temp.isValid())
        return 2;
    QJsonObject combined;
    QJsonArray strategies, cycles, warnings, processes;
    QByteArray markdown("# QML 页面内存测量\n\n");
    int status = 0;
    auto run = [&](scenario::ReleaseStrategy strategy, bool control) {
        const QString key = scenario::strategyKey(strategy);
        const QString tag = control ? "control" : key;
        const QString json = temp.filePath(tag + ".json");
        const QString md = temp.filePath(tag + ".md");
        // QCommandLineParser takes the last value of repeated options.
        QStringList args = arguments;
        args << "--strategy" << key << "--json" << json;
        if (!markdownPath.isEmpty())
            args << "--markdown" << md;
        if (control && !controlOnly)
            args << "--control";
        QProcess worker;
        worker.setProcessChannelMode(QProcess::ForwardedChannels);
        worker.start(QCoreApplication::applicationFilePath(), args);
        if (!worker.waitForStarted())
            return false;
        if (!worker.waitForFinished(timeoutMs)) {
            QTextStream(stderr) << tag << " 测量超时 (" << timeoutMs << " ms)" << Qt::endl;
            worker.kill();
            worker.waitForFinished(5000);
            return false;
        }
        if (worker.exitStatus() != QProcess::NormalExit)
            return false;
        status = qMax(status, worker.exitCode());
        QFile raw(json), rendered(md);
        if (!raw.open(QIODevice::ReadOnly) || (!markdownPath.isEmpty() && !rendered.open(QIODevice::ReadOnly)))
            return false;
        const auto doc = QJsonDocument::fromJson(raw.readAll());
        if (!doc.isObject())
            return false;
        auto report = doc.object();
        if (rendered.isOpen()) {
            auto section = rendered.readAll();
            section.replace("\n### ", "\n#### ");
            section.replace("\n## ", "\n### ");
            section.replace("# QML 页面内存占用测试结果", "## " + tag.toUtf8());
            markdown += section + "\n";
        }
        for (const auto &warning : report["warnings"].toArray())
            warnings.append(tag + ": " + warning.toString());
        if (control) {
            combined["control"] = report;
            return true;
        }
        if (strategies.isEmpty()) {
            combined = report;
            auto meta = combined["meta"].toObject();
            meta["processScope"] = key;
            meta["isolatedStrategies"] = true;
            combined["meta"] = meta;
        }
        for (const auto &row : report["strategies"].toArray())
            strategies.append(row);
        for (const auto &row : report["cycles"].toArray())
            cycles.append(row);
        processes.append(QJsonObject{{"strategy", key}, {"meta", report["meta"]},
                                     {"processStart", report["processStart"]},
                                     {"processEnd", report["processEnd"]}});
        return true;
    };
    if (!controlOnly) {
        for (auto strategy : scenario::allStrategies()) {
            const QString reason = scenario::inapplicableReason(kind, strategy);
            if (!reason.isEmpty()) {
                strategies.append(QJsonObject{{"key", scenario::strategyKey(strategy)},
                                              {"name", scenario::strategyName(strategy)},
                                              {"description", scenario::strategyDescription(strategy)},
                                              {"supported", false}, {"note", reason},
                                              {"deltas", QJsonObject{}}, {"snapshots", QJsonObject{}},
                                              {"vanishedRegions", QJsonValue::Null}});
                markdown += "## " + scenario::strategyKey(strategy).toUtf8() + "\n\n"
                          + reason.toUtf8() + "\n\n";
                continue;
            }
            if (!run(strategy, false))
                return 2;
        }
    }
    if (!run(scenario::ReleaseStrategy::DeleteImmediate, true))
        return 2;
    if (controlOnly) {
        combined = combined["control"].toObject();
    } else {
        combined["strategies"] = strategies;
        combined["cycles"] = cycles;
        combined["warnings"] = warnings;
        combined["processes"] = processes;
    }
    if (!save(jsonPath, QJsonDocument(combined).toJson()) || !save(markdownPath, markdown)) {
        QTextStream(stderr) << "无法写入汇总报告" << Qt::endl;
        return 2;
    }
    QTextStream out(stdout);
    if (!jsonPath.isEmpty())
        out << "汇总 JSON: " << jsonPath << Qt::endl;
    if (!markdownPath.isEmpty())
        out << "汇总 Markdown: " << markdownPath << Qt::endl;
    return status;
}
