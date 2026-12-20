/*
 * SPDX-FileCopyrightText: 2026 Dolphin Contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "dolphin_aipanelsettings.h"
#include "panels/ai/aiagentsettingsdialog.h"
#include "panels/ai/aipanel.h"
#include "testenvironment.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalSpy>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QToolButton>
#include <QTreeWidget>
#include <QUrl>

namespace
{

QString createTempFile(const QString &baseDir, const QString &relativePath, const QByteArray &content = "test")
{
    const QString fullPath = QDir(baseDir).filePath(relativePath);
    QDir().mkpath(QFileInfo(fullPath).path());
    QFile file(fullPath);
    if (file.open(QIODevice::WriteOnly)) {
        file.write(content);
        file.close();
    }
    return QFileInfo(fullPath).canonicalFilePath();
}

QString createExecutableScript(const QString &baseDir, const QString &fileName, const QByteArray &scriptBody)
{
    const QString fullPath = QDir(baseDir).filePath(fileName);
    QFile file(fullPath);
    if (file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        file.write(scriptBody);
        file.close();
        file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner | QFileDevice::ReadGroup | QFileDevice::ExeGroup
                            | QFileDevice::ReadOther | QFileDevice::ExeOther);
    }
    return QFileInfo(fullPath).canonicalFilePath();
}

} // namespace

class AiPanelSettingsTest : public QObject
{
    Q_OBJECT

public:
    static void initMain()
    {
        TestEnvironment::isolate();
    }

private Q_SLOTS:
    void initTestCase();
    void init();
    void testSettingsPersistenceAcrossPanelInstances();
    void testCustomCliAgentConfigurationAndExecution();
    void testSettingsDialogRedetectAndSaveFlow();
    void testSettingsDialogCancelDoesNotOverwriteSettings();
};

void AiPanelSettingsTest::initTestCase()
{
    QStandardPaths::setTestModeEnabled(true);
}

void AiPanelSettingsTest::init()
{
    AiPanelSettings::self()->setDefaults();
    AiPanelSettings::self()->save();
    AiPanelSettings::self()->load();
}

void AiPanelSettingsTest::testSettingsPersistenceAcrossPanelInstances()
{
    const QString shPath = QStandardPaths::findExecutable(QStringLiteral("sh"));
    QVERIFY(!shPath.isEmpty());

    auto makeRegistry = [shPath]() {
        return std::make_unique<AiAgentRegistry>([shPath](const QString &name) {
            if (name == QLatin1String("claude") || name == QLatin1String("gemini") || name == shPath) {
                return shPath;
            }
            return QString();
        });
    };

    // Panel 1: verify defaults, then change agent & recursive toggle
    {
        AiPanel panel1(makeRegistry());
        QCOMPARE(panel1.selectedAgentId(), QStringLiteral("claude"));
        QVERIFY(panel1.includeSubfolders());
        QCOMPARE(panel1.agentRunner()->timeoutMs(), 0);

        auto *settingsButton = panel1.findChild<QToolButton *>(QStringLiteral("settingsButton"));
        QVERIFY(settingsButton);

        panel1.setSelectedAgentId(QStringLiteral("gemini"));
        panel1.setIncludeSubfolders(false);

        QCOMPARE(AiPanelSettings::preferredAgentId(), QStringLiteral("gemini"));
        QCOMPARE(AiPanelSettings::recursiveSearchDefault(), false);
    }

    // Configure custom CLI and timeout in KConfigXT and reload from disk
    AiPanelSettings::setCustomAgentCommand(shPath);
    AiPanelSettings::setCustomAgentArgs(QStringLiteral("-c 'echo {cwd}'"));
    AiPanelSettings::setTimeoutSeconds(45);
    AiPanelSettings::self()->save();
    AiPanelSettings::self()->load();

    // Panel 2: should restore all persisted settings on construction
    {
        AiPanel panel2(makeRegistry());
        QCOMPARE(panel2.selectedAgentId(), QStringLiteral("gemini"));
        QCOMPARE(panel2.includeSubfolders(), false);
        QCOMPARE(panel2.agentRunner()->timeoutMs(), 45000);
        QCOMPARE(panel2.agentRegistry()->customAdapter()->command(), shPath);
        QCOMPARE(panel2.agentRegistry()->customAdapter()->argsTemplate(), QStringLiteral("-c 'echo {cwd}'"));
        QVERIFY(panel2.agentRegistry()->customAdapter()->isAvailable());

        auto *agentCombo = panel2.findChild<QComboBox *>(QStringLiteral("agentComboBox"));
        QVERIFY(agentCombo);
        QVERIFY(agentCombo->findData(QStringLiteral("custom")) >= 0);

        // Changing settings externally and calling readSettings() applies updates
        AiPanelSettings::setPreferredAgentId(QStringLiteral("custom"));
        AiPanelSettings::setRecursiveSearchDefault(true);
        AiPanelSettings::setTimeoutSeconds(15);
        AiPanelSettings::self()->save();

        panel2.readSettings();

        QCOMPARE(panel2.selectedAgentId(), QStringLiteral("custom"));
        QCOMPARE(panel2.includeSubfolders(), true);
        QCOMPARE(panel2.agentRunner()->timeoutMs(), 15000);
    }
}

void AiPanelSettingsTest::testCustomCliAgentConfigurationAndExecution()
{
    QTemporaryDir workDir;
    QVERIFY(workDir.isValid());
    const QString invoicePath = createTempFile(workDir.path(), QStringLiteral("invoice-2026.pdf"), "pdf-data");

    QTemporaryDir binDir;
    QVERIFY(binDir.isValid());
    const QString scriptPath = createExecutableScript(
        binDir.path(),
        QStringLiteral("custom_agent.sh"),
        QByteArrayLiteral(
            "#!/bin/sh\n"
            "cwd_arg=\"$1\"\n"
            "prompt_arg=\"$2\"\n"
            "if [ -n \"$cwd_arg\" ] && echo \"$prompt_arg\" | grep -q 'invoices'; then\n"
            "  printf '%s\\n' '{\"summary\":\"Found custom invoice\",\"matches\":[{\"path\":\"invoice-2026.pdf\",\"reason\":\"Matched via custom CLI\"}]}'\n"
            "else\n"
            "  printf '%s\\n' '{\"summary\":\"No match\",\"matches\":[]}'\n"
            "fi\n"));
    QVERIFY(!scriptPath.isEmpty());

    // Persist custom agent command and args template
    AiPanelSettings::setCustomAgentCommand(scriptPath);
    AiPanelSettings::setCustomAgentArgs(QStringLiteral("{cwd} {prompt}"));
    AiPanelSettings::setPreferredAgentId(QStringLiteral("custom"));
    AiPanelSettings::self()->save();
    AiPanelSettings::self()->load();

    // Registry with no built-in agents detected; only resolves our custom script
    auto registry = std::make_unique<AiAgentRegistry>([scriptPath](const QString &name) {
        return name == scriptPath ? scriptPath : QString();
    });

    AiPanel panel(std::move(registry));
    const QUrl baseUrl = QUrl::fromLocalFile(workDir.path());
    panel.setUrl(baseUrl);

    QCOMPARE(panel.selectedAgentId(), QStringLiteral("custom"));

    auto *promptInput = panel.findChild<QPlainTextEdit *>(QStringLiteral("promptInput"));
    auto *submitButton = panel.findChild<QPushButton *>(QStringLiteral("submitButton"));
    QVERIFY(promptInput);
    QVERIFY(submitButton);

    QSignalSpy resultsSpy(&panel, &AiPanel::searchResultsReady);

    promptInput->setPlainText(QStringLiteral("find my invoices"));
    QVERIFY(submitButton->isEnabled());
    submitButton->click();

    QVERIFY(resultsSpy.wait(5000));
    QCOMPARE(resultsSpy.count(), 1);
    QCOMPARE(resultsSpy.at(0).at(0).toUrl(), baseUrl);
    QCOMPARE(resultsSpy.at(0).at(1).toString(), QStringLiteral("Found custom invoice"));

    const QList<QUrl> matchedUrls = resultsSpy.at(0).at(2).value<QList<QUrl>>();
    QCOMPARE(matchedUrls.size(), 1);
    QCOMPARE(matchedUrls.at(0), QUrl::fromLocalFile(invoicePath));
}

void AiPanelSettingsTest::testSettingsDialogRedetectAndSaveFlow()
{
    bool codexInstalled = false;
    AiAgentRegistry registry([&codexInstalled](const QString &name) {
        if (name == QLatin1String("claude")) {
            return QStringLiteral("/usr/bin/claude");
        }
        if (codexInstalled && name == QLatin1String("codex")) {
            return QStringLiteral("/usr/local/bin/codex");
        }
        return QString();
    });

    AiAgentSettingsDialog dialog(&registry);

    auto *agentsTree = dialog.findChild<QTreeWidget *>(QStringLiteral("detectedAgentsTree"));
    auto *redetectButton = dialog.findChild<QPushButton *>(QStringLiteral("redetectButton"));
    auto *customCommandEdit = dialog.findChild<QLineEdit *>(QStringLiteral("customCommandEdit"));
    auto *customArgsEdit = dialog.findChild<QLineEdit *>(QStringLiteral("customArgsEdit"));
    auto *timeoutSpinBox = dialog.findChild<QSpinBox *>(QStringLiteral("timeoutSpinBox"));

    QVERIFY(agentsTree);
    QVERIFY(redetectButton);
    QVERIFY(customCommandEdit);
    QVERIFY(customArgsEdit);
    QVERIFY(timeoutSpinBox);

    auto findRowText = [agentsTree](const QString &agentId) -> QString {
        for (int i = 0; i < agentsTree->topLevelItemCount(); ++i) {
            QTreeWidgetItem *item = agentsTree->topLevelItem(i);
            if (item->data(0, Qt::UserRole).toString() == agentId) {
                return item->text(1);
            }
        }
        return {};
    };

    QCOMPARE(findRowText(QStringLiteral("claude")), QStringLiteral("/usr/bin/claude"));
    QCOMPARE(findRowText(QStringLiteral("codex")), QStringLiteral("Not found in PATH"));

    // Simulate codex becoming available in PATH and clicking Redetect
    codexInstalled = true;
    redetectButton->click();
    QCOMPARE(findRowText(QStringLiteral("codex")), QStringLiteral("/usr/local/bin/codex"));

    // Fill in custom CLI fields and timeout, then accept the dialog
    customCommandEdit->setText(QStringLiteral("/opt/bin/my-ai"));
    customArgsEdit->setText(QStringLiteral("--cwd {cwd} --query {prompt}"));
    timeoutSpinBox->setValue(120);

    dialog.accept();

    // Reload from disk to verify persistence
    AiPanelSettings::self()->load();
    QCOMPARE(AiPanelSettings::customAgentCommand(), QStringLiteral("/opt/bin/my-ai"));
    QCOMPARE(AiPanelSettings::customAgentArgs(), QStringLiteral("--cwd {cwd} --query {prompt}"));
    QCOMPARE(AiPanelSettings::timeoutSeconds(), 120);
}

void AiPanelSettingsTest::testSettingsDialogCancelDoesNotOverwriteSettings()
{
    AiPanelSettings::setCustomAgentCommand(QStringLiteral("/usr/bin/original-agent"));
    AiPanelSettings::setCustomAgentArgs(QStringLiteral("{prompt}"));
    AiPanelSettings::setTimeoutSeconds(30);
    AiPanelSettings::self()->save();

    AiAgentRegistry registry([](const QString &) {
        return QString();
    });

    AiAgentSettingsDialog dialog(&registry);
    QCOMPARE(dialog.customAgentCommand(), QStringLiteral("/usr/bin/original-agent"));
    QCOMPARE(dialog.customAgentArgs(), QStringLiteral("{prompt}"));
    QCOMPARE(dialog.timeoutSeconds(), 30);

    dialog.setCustomAgentCommand(QStringLiteral("/usr/bin/discarded-agent"));
    dialog.setCustomAgentArgs(QStringLiteral("--discard {cwd}"));
    dialog.setTimeoutSeconds(99);
    dialog.reject();

    AiPanelSettings::self()->load();
    QCOMPARE(AiPanelSettings::customAgentCommand(), QStringLiteral("/usr/bin/original-agent"));
    QCOMPARE(AiPanelSettings::customAgentArgs(), QStringLiteral("{prompt}"));
    QCOMPARE(AiPanelSettings::timeoutSeconds(), 30);
}

QTEST_MAIN(AiPanelSettingsTest)
#include "aipanelsettingstest.moc"
