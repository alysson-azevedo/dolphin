/*
 * SPDX-FileCopyrightText: 2026 Dolphin Contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "panels/ai/aipanel.h"
#include "dolphin_aipanelsettings.h"
#include "testenvironment.h"

#include <KFileItem>
#include <KMessageWidget>

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QTextBrowser>
#include <QToolButton>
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

class AiPanelTest : public QObject
{
    Q_OBJECT

public:
    static void initMain()
    {
        TestEnvironment::isolate();
    }

private Q_SLOTS:
    void init();
    void testNonLocalUrlWarningAndEnableOnLocal();
    void testNoAgentDetectedBanner();
    void testSelectionOnlyChip();
    void testClearResultsButton();
    void testSearchStreamingMultiTurnAndNewConversation();
    void testCancelActiveSearch();
};

void AiPanelTest::init()
{
    AiPanelSettings::self()->setDefaults();
    AiPanelSettings::self()->save();
}

void AiPanelTest::testNonLocalUrlWarningAndEnableOnLocal()
{
    const QString shPath = QStandardPaths::findExecutable(QStringLiteral("sh"));
    QVERIFY(!shPath.isEmpty());

    auto registry = std::make_unique<AiAgentRegistry>([shPath](const QString &name) {
        return name == QLatin1String("claude") ? shPath : QString();
    });

    AiPanel panel(std::move(registry));
    auto *nonLocalBanner = panel.findChild<KMessageWidget *>(QStringLiteral("nonLocalBanner"));
    auto *noAgentBanner = panel.findChild<KMessageWidget *>(QStringLiteral("noAgentBanner"));
    auto *promptInput = panel.findChild<QPlainTextEdit *>(QStringLiteral("promptInput"));
    auto *submitButton = panel.findChild<QPushButton *>(QStringLiteral("submitButton"));

    QVERIFY(nonLocalBanner);
    QVERIFY(noAgentBanner);
    QVERIFY(promptInput);
    QVERIFY(submitButton);

    // Non-local trash:/ URL shows warning and disables prompt submission
    panel.setUrl(QUrl(QStringLiteral("trash:/")));
    QVERIFY(!nonLocalBanner->isHidden());
    QVERIFY(noAgentBanner->isHidden());
    QVERIFY(!promptInput->isEnabled());
    QVERIFY(!submitButton->isEnabled());

    // Non-local sftp:// URL also shows warning and disables prompt submission
    panel.setUrl(QUrl(QStringLiteral("sftp://example.com/home/user")));
    QVERIFY(!nonLocalBanner->isHidden());
    QVERIFY(!promptInput->isEnabled());
    QVERIFY(!submitButton->isEnabled());

    // Local directory hides warning and enables prompt submission
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    panel.setUrl(QUrl::fromLocalFile(tempDir.path()));

    QVERIFY(nonLocalBanner->isHidden());
    QVERIFY(noAgentBanner->isHidden());
    QVERIFY(promptInput->isEnabled());
    QVERIFY(!submitButton->isEnabled()); // Empty prompt keeps Search disabled

    promptInput->setPlainText(QStringLiteral("Find photos"));
    QVERIFY(submitButton->isEnabled());
}

void AiPanelTest::testNoAgentDetectedBanner()
{
    const QString shPath = QStandardPaths::findExecutable(QStringLiteral("sh"));
    QVERIFY(!shPath.isEmpty());

    auto registry = std::make_unique<AiAgentRegistry>([shPath](const QString &name) {
        return name == shPath ? shPath : QString();
    });

    AiPanel panel(std::move(registry));
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    panel.setUrl(QUrl::fromLocalFile(tempDir.path()));

    auto *nonLocalBanner = panel.findChild<KMessageWidget *>(QStringLiteral("nonLocalBanner"));
    auto *noAgentBanner = panel.findChild<KMessageWidget *>(QStringLiteral("noAgentBanner"));
    auto *agentCombo = panel.findChild<QComboBox *>(QStringLiteral("agentComboBox"));
    auto *promptInput = panel.findChild<QPlainTextEdit *>(QStringLiteral("promptInput"));
    auto *submitButton = panel.findChild<QPushButton *>(QStringLiteral("submitButton"));

    QVERIFY(nonLocalBanner->isHidden());
    QVERIFY(!noAgentBanner->isHidden());
    QVERIFY(!agentCombo->isEnabled());
    QVERIFY(!promptInput->isEnabled());
    QVERIFY(!submitButton->isEnabled());

    // Configuring a custom CLI command in settings and refreshing enables the panel
    AiPanelSettings::setCustomAgentCommand(shPath);
    AiPanelSettings::setCustomAgentArgs(QStringLiteral("-c 'echo ok'"));
    AiPanelSettings::self()->save();
    panel.readSettings();

    QVERIFY(noAgentBanner->isHidden());
    QVERIFY(agentCombo->isEnabled());
    QCOMPARE(panel.selectedAgentId(), QStringLiteral("custom"));
    QVERIFY(promptInput->isEnabled());
}

void AiPanelTest::testSelectionOnlyChip()
{
    const QString shPath = QStandardPaths::findExecutable(QStringLiteral("sh"));
    QVERIFY(!shPath.isEmpty());

    auto registry = std::make_unique<AiAgentRegistry>([shPath](const QString &name) {
        return name == QLatin1String("claude") ? shPath : QString();
    });

    AiPanel panel(std::move(registry));
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    const QString fileA = createTempFile(tempDir.path(), QStringLiteral("a.txt"));
    const QString fileB = createTempFile(tempDir.path(), QStringLiteral("b.txt"));
    panel.setUrl(QUrl::fromLocalFile(tempDir.path()));

    auto *selectionButton = panel.findChild<QToolButton *>(QStringLiteral("selectionOnlyButton"));
    QVERIFY(selectionButton);
    QVERIFY(selectionButton->isHidden());
    QVERIFY(!panel.restrictToSelection());

    KFileItemList twoItems;
    twoItems.append(KFileItem(QUrl::fromLocalFile(fileA)));
    twoItems.append(KFileItem(QUrl::fromLocalFile(fileB)));
    panel.setSelection(twoItems);

    QVERIFY(!selectionButton->isHidden());
    QVERIFY(selectionButton->text().contains(QLatin1Char('2')));
    QVERIFY(!panel.restrictToSelection());

    selectionButton->setChecked(true);
    QVERIFY(panel.restrictToSelection());

    KFileItemList oneItem;
    oneItem.append(KFileItem(QUrl::fromLocalFile(fileA)));
    panel.setSelection(oneItem);
    QVERIFY(!selectionButton->isHidden());
    QVERIFY(selectionButton->text().contains(QLatin1Char('1')));
    QVERIFY(panel.restrictToSelection());

    panel.setSelection(KFileItemList{});
    QVERIFY(selectionButton->isHidden());
    QVERIFY(!selectionButton->isChecked());
    QVERIFY(!panel.restrictToSelection());
}

void AiPanelTest::testClearResultsButton()
{
    auto registry = std::make_unique<AiAgentRegistry>([](const QString &) {
        return QString();
    });

    AiPanel panel(std::move(registry));
    auto *clearResultsButton = panel.findChild<QToolButton *>(QStringLiteral("clearResultsButton"));
    QVERIFY(clearResultsButton);
    QVERIFY(!clearResultsButton->isEnabled());

    QSignalSpy clearSpy(&panel, &AiPanel::clearSearchResultsRequested);

    panel.setHasActiveSearchResults(true);
    QVERIFY(clearResultsButton->isEnabled());

    clearResultsButton->click();
    QCOMPARE(clearSpy.count(), 1);

    panel.setHasActiveSearchResults(false);
    QVERIFY(!clearResultsButton->isEnabled());
}

void AiPanelTest::testSearchStreamingMultiTurnAndNewConversation()
{
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    const QString catPath = createTempFile(tempDir.path(), QStringLiteral("cat.jpg"));
    const QString dogPath = createTempFile(tempDir.path(), QStringLiteral("dog.jpg"));

    QTemporaryDir binDir;
    QVERIFY(binDir.isValid());
    const QString scriptPath =
        createExecutableScript(binDir.path(),
                               QStringLiteral("mock_claude.sh"),
                               QByteArrayLiteral("#!/bin/sh\n"
                                                 "echo '{\"type\":\"system\",\"subtype\":\"init\",\"session_id\":\"sess-42\"}'\n"
                                                 "echo '{\"type\":\"assistant\",\"message\":{\"content\":[{\"type\":\"tool_use\",\"name\":\"Glob\"}]}}'\n"
                                                 "if echo \"$*\" | grep -q 'dogs'; then\n"
                                                 "  echo '{\"type\":\"result\",\"subtype\":\"success\",\"session_id\":\"sess-42\","
                                                 "\"result\":\"{\\\"summary\\\":\\\"Found dog "
                                                 "photos\\\",\\\"matches\\\":[{\\\"path\\\":\\\"dog.jpg\\\",\\\"reason\\\":\\\"Matches dog query\\\"}]}\"}'\n"
                                                 "else\n"
                                                 "  echo '{\"type\":\"result\",\"subtype\":\"success\",\"session_id\":\"sess-42\","
                                                 "\"result\":\"{\\\"summary\\\":\\\"Found cat "
                                                 "photos\\\",\\\"matches\\\":[{\\\"path\\\":\\\"cat.jpg\\\",\\\"reason\\\":\\\"Matches cat query\\\"}]}\"}'\n"
                                                 "fi\n"));
    QVERIFY(!scriptPath.isEmpty());

    auto registry = std::make_unique<AiAgentRegistry>([scriptPath](const QString &name) {
        return name == QLatin1String("claude") ? scriptPath : QString();
    });

    AiPanel panel(std::move(registry));
    const QUrl baseUrl = QUrl::fromLocalFile(tempDir.path());
    panel.setUrl(baseUrl);

    auto *promptInput = panel.findChild<QPlainTextEdit *>(QStringLiteral("promptInput"));
    auto *submitButton = panel.findChild<QPushButton *>(QStringLiteral("submitButton"));
    auto *conversationView = panel.findChild<QTextBrowser *>(QStringLiteral("conversationView"));
    auto *newConversationButton = panel.findChild<QToolButton *>(QStringLiteral("newConversationButton"));
    auto *progressWidget = panel.findChild<QWidget *>(QStringLiteral("progressWidget"));

    QVERIFY(promptInput);
    QVERIFY(submitButton);
    QVERIFY(conversationView);
    QVERIFY(newConversationButton);
    QVERIFY(progressWidget);

    QSignalSpy progressSpy(panel.agentRunner(), &AiAgentRunner::progressUpdated);
    QSignalSpy resultsSpy(&panel, &AiPanel::searchResultsReady);

    // Turn 1
    promptInput->setPlainText(QStringLiteral("find cat photos"));
    submitButton->click();

    QVERIFY(resultsSpy.wait(5000));
    QCOMPARE(resultsSpy.count(), 1);
    QVERIFY(progressSpy.count() >= 1);
    QVERIFY(!panel.isRunning());
    QVERIFY(progressWidget->isHidden());

    const QList<QVariant> turn1Args = resultsSpy.at(0);
    QCOMPARE(turn1Args.at(0).toUrl(), baseUrl);
    QCOMPARE(turn1Args.at(1).toString(), QStringLiteral("Found cat photos"));
    const QList<QUrl> turn1Urls = turn1Args.at(2).value<QList<QUrl>>();
    QCOMPARE(turn1Urls.size(), 1);
    QCOMPARE(turn1Urls.at(0), QUrl::fromLocalFile(catPath));

    QCOMPARE(panel.agentRunner()->currentSessionId(), QStringLiteral("sess-42"));
    QVERIFY(conversationView->toPlainText().contains(QStringLiteral("find cat photos")));
    QVERIFY(conversationView->toPlainText().contains(QStringLiteral("Found cat photos")));
    QVERIFY(conversationView->toPlainText().contains(QStringLiteral("cat.jpg")));
    QVERIFY(conversationView->toPlainText().contains(QStringLiteral("Matches cat query")));

    // Turn 2 (multi-turn)
    promptInput->setPlainText(QStringLiteral("now find dogs"));
    QTest::keyClick(promptInput, Qt::Key_Return);

    QVERIFY(resultsSpy.wait(5000));
    QCOMPARE(resultsSpy.count(), 2);

    const QList<QUrl> turn2Urls = resultsSpy.at(1).at(2).value<QList<QUrl>>();
    QCOMPARE(turn2Urls.size(), 1);
    QCOMPARE(turn2Urls.at(0), QUrl::fromLocalFile(dogPath));
    QVERIFY(conversationView->toPlainText().contains(QStringLiteral("find cat photos")));
    QVERIFY(conversationView->toPlainText().contains(QStringLiteral("now find dogs")));
    QVERIFY(conversationView->toPlainText().contains(QStringLiteral("Found dog photos")));

    // Re-apply Turn 1 results via clickable history anchor
    Q_EMIT conversationView->anchorClicked(QUrl(QStringLiteral("dolphin-ai://apply-turn/0")));
    QCOMPARE(resultsSpy.count(), 3);
    const QList<QUrl> reappliedUrls = resultsSpy.at(2).at(2).value<QList<QUrl>>();
    QCOMPARE(reappliedUrls.size(), 1);
    QCOMPARE(reappliedUrls.at(0), QUrl::fromLocalFile(catPath));

    // New conversation clears history and resets session
    newConversationButton->click();
    QVERIFY(panel.agentRunner()->currentSessionId().isEmpty());
    QVERIFY(panel.agentRunner()->conversationHistory().isEmpty());
    QVERIFY(!conversationView->toPlainText().contains(QStringLiteral("find cat photos")));
    QVERIFY(!conversationView->toPlainText().contains(QStringLiteral("now find dogs")));
}

void AiPanelTest::testCancelActiveSearch()
{
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());

    QTemporaryDir binDir;
    QVERIFY(binDir.isValid());
    const QString scriptPath =
        createExecutableScript(binDir.path(),
                               QStringLiteral("mock_slow_claude.sh"),
                               QByteArrayLiteral("#!/bin/sh\n"
                                                 "echo '{\"type\":\"assistant\",\"message\":{\"content\":[{\"type\":\"tool_use\",\"name\":\"Read\"}]}}'\n"
                                                 "sleep 30\n"));
    QVERIFY(!scriptPath.isEmpty());

    auto registry = std::make_unique<AiAgentRegistry>([scriptPath](const QString &name) {
        return name == QLatin1String("claude") ? scriptPath : QString();
    });

    AiPanel panel(std::move(registry));
    panel.setUrl(QUrl::fromLocalFile(tempDir.path()));

    auto *promptInput = panel.findChild<QPlainTextEdit *>(QStringLiteral("promptInput"));
    auto *submitButton = panel.findChild<QPushButton *>(QStringLiteral("submitButton"));
    auto *progressWidget = panel.findChild<QWidget *>(QStringLiteral("progressWidget"));
    auto *progressLabel = panel.findChild<QLabel *>(QStringLiteral("progressLabel"));
    auto *conversationView = panel.findChild<QTextBrowser *>(QStringLiteral("conversationView"));

    QSignalSpy progressSpy(panel.agentRunner(), &AiAgentRunner::progressUpdated);
    QSignalSpy cancelledSpy(panel.agentRunner(), &AiAgentRunner::cancelled);
    QSignalSpy failedSpy(panel.agentRunner(), &AiAgentRunner::failed);

    promptInput->setPlainText(QStringLiteral("slow search"));
    submitButton->click();

    QVERIFY(progressSpy.wait(5000));
    QVERIFY(panel.isRunning());
    QVERIFY(!progressWidget->isHidden());
    QVERIFY(submitButton->isEnabled());
    QVERIFY(!progressLabel->text().isEmpty());

    // Clicking the dynamic button while running cancels the active search
    submitButton->click();

    QVERIFY(cancelledSpy.wait(5000));
    QCOMPARE(cancelledSpy.count(), 1);
    QCOMPARE(failedSpy.count(), 0);
    QVERIFY(!panel.isRunning());
    QVERIFY(progressWidget->isHidden());
    QVERIFY(conversationView->toPlainText().contains(QStringLiteral("slow search")));
}

QTEST_MAIN(AiPanelTest)
#include "aipaneltest.moc"
