#include "test_report.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTextStream>

#include <cstdio>

namespace uitest {

void TestReport::add(const ScenarioResult& result)
{
    m_results.append(result);
}

bool TestReport::allPassed() const
{
    for (const ScenarioResult& r : m_results) {
        if (!r.passed) {
            return false;
        }
    }
    return true;
}

int TestReport::totalChecks() const
{
    int n = 0;
    for (const ScenarioResult& r : m_results) {
        n += r.checks.size();
    }
    return n;
}

int TestReport::failedChecks() const
{
    int n = 0;
    for (const ScenarioResult& r : m_results) {
        for (const Check& c : r.checks) {
            if (!c.passed) {
                ++n;
            }
        }
    }
    return n;
}

bool TestReport::writeJson(const QString& path) const
{
    QJsonArray scenarios;
    for (const ScenarioResult& r : m_results) {
        QJsonObject obj;
        obj["name"]       = r.name;
        obj["title"]      = r.title;
        obj["passed"]     = r.passed;
        obj["durationMs"] = static_cast<double>(r.durationMs);
        obj["summary"]    = r.summary;

        QJsonArray checks;
        for (const Check& c : r.checks) {
            QJsonObject co;
            co["name"]   = c.name;
            co["passed"] = c.passed;
            co["detail"] = c.detail;
            checks.append(co);
        }
        obj["checks"] = checks;
        scenarios.append(obj);
    }

    QJsonObject root;
    root["generatedAt"]   = QDateTime::currentDateTime().toString(Qt::ISODate);
    root["allPassed"]     = allPassed();
    root["totalChecks"]   = totalChecks();
    root["failedChecks"]  = failedChecks();
    root["scenarioCount"] = static_cast<int>(m_results.size());
    root["scenarios"]     = scenarios;

    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    file.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    file.close();
    return true;
}

bool TestReport::writeMarkdown(const QString& path) const
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    QTextStream out(&file);
    out.setEncoding(QStringConverter::Utf8);

    out << "# Qt UI DLL 动态加载 / 卸载 测试报告\n\n";
    out << "- 生成时间: " << QDateTime::currentDateTime().toString(Qt::ISODate) << "\n";
    out << "- 场景数: " << m_results.size() << "\n";
    out << "- 检查项: " << totalChecks() << " (失败 " << failedChecks() << ")\n";
    out << "- 总结果: " << (allPassed() ? QStringLiteral("**全部通过**") : QStringLiteral("**存在失败项**")) << "\n\n";

    for (const ScenarioResult& r : m_results) {
        out << "## " << r.name << " — " << r.title << "\n\n";
        out << "结果: " << (r.passed ? QStringLiteral("通过") : QStringLiteral("失败"))
            << " | 耗时: " << r.durationMs << " ms\n\n";
        out << "| 检查项 | 结果 | 说明 |\n";
        out << "| --- | --- | --- |\n";
        for (const Check& c : r.checks) {
            out << "| " << c.name << " | " << (c.passed ? QStringLiteral("✅ 通过") : QStringLiteral("❌ 失败"))
                << " | " << c.detail << " |\n";
        }
        out << "\n";
        if (!r.summary.isEmpty()) {
            out << "**小结**: " << r.summary << "\n\n";
        }
    }
    out.flush();
    file.close();
    return true;
}

void TestReport::printToConsole() const
{
    std::printf("\n================ Qt UI DLL 加载 / 卸载测试 ================\n");
    for (const ScenarioResult& r : m_results) {
        std::printf("\n[%s] %s - %s (%lld ms)\n",
                    r.passed ? "PASS" : "FAIL",
                    r.name.toUtf8().constData(),
                    r.title.toUtf8().constData(),
                    static_cast<long long>(r.durationMs));
        for (const Check& c : r.checks) {
            std::printf("   %s %s%s%s\n",
                        c.passed ? "[OK]  " : "[XX]  ",
                        c.name.toUtf8().constData(),
                        c.detail.isEmpty() ? "" : "  ->  ",
                        c.detail.toUtf8().constData());
        }
        if (!r.summary.isEmpty()) {
            std::printf("   小结: %s\n", r.summary.toUtf8().constData());
        }
    }
    std::printf("\n----------------------------------------------------------\n");
    std::printf("场景 %d 个 / 检查项 %d 个 / 失败 %d 个 / 总结果 %s\n",
                static_cast<int>(m_results.size()),
                totalChecks(),
                failedChecks(),
                allPassed() ? "PASS" : "FAIL");
    std::printf("==========================================================\n");
    std::fflush(stdout);
}

} // namespace uitest
