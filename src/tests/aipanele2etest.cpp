/*
 * SPDX-FileCopyrightText: 2026 Dolphin Contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "dolphin_aipanelsettings.h"
#include "dolphindockwidget.h"
#include "dolphinmainwindow.h"
#include "dolphinviewcontainer.h"
#include "panels/ai/aipanel.h"
#include "testdir.h"
#include "testenvironment.h"
#include "views/dolphinview.h"

#include <KActionCollection>
#include <KFileItem>
#include <KMessageWidget>
#include <KStandardAction>

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QKeySequence>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QTextBrowser>
#include <QToolButton>
#include <QUrl>

namespace
{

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

QByteArray makeMinimalPng()
{
    // Valid 1x1 RGB PNG
    static const unsigned char pngBytes[] = {
        0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00,
        0x01, 0x08, 0x02, 0x00, 0x00, 0x00, 0x90, 0x77, 0x53, 0xde, 0x00, 0x00, 0x00, 0x0c, 0x49, 0x44, 0x41, 0x54, 0x08, 0xd7, 0x63, 0xf8, 0xcf,
        0xc0, 0x00, 0x00, 0x03, 0x01, 0x01, 0x00, 0x18, 0xdd, 0x8d, 0xb0, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82,
    };
    return QByteArray(reinterpret_cast<const char *>(pngBytes), sizeof(pngBytes));
}

} // namespace

class AiPanelE2ETest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void cleanupTestCase();

    void testFullMainWindowAiSearchFlow();
    void testNonRecursiveAndSelectionOnlyAndCancel();
    void testNonLocalUrlAndSettingsPersistence();

private:
    QTemporaryDir m_mockBinDir;
    QByteArray m_originalPath;
    QString m_argsLogPath;
    TestDir *m_testDir = nullptr;
    DolphinMainWindow *m_mainWindow = nullptr;
    AiPanel *m_aiPanel = nullptr;
};

void AiPanelE2ETest::initTestCase()
{
    QVERIFY(m_mockBinDir.isValid());
    m_argsLogPath = m_mockBinDir.filePath(QStringLiteral("agy_invocations.log"));

    const QByteArray mockAgyScript =
        "#!/bin/sh\n"
        "LOG_FILE=\""
        + m_argsLogPath.toUtf8()
        + "\"\n"
          "printf 'ARGS:' >> \"$LOG_FILE\"\n"
          "for a in \"$@\"; do printf ' [%s]' \"$a\" >> \"$LOG_FILE\"; done\n"
          "printf '\\n' >> \"$LOG_FILE\"\n"
          "HAS_RESUME=0\n"
          "PROMPT_ARG=\"\"\n"
          "for a in \"$@\"; do\n"
          "  if [ \"$a\" = \"--resume\" ]; then HAS_RESUME=1; fi\n"
          "  case \"$a\" in\n"
          "    --print=*) PROMPT_ARG=\"${a#--print=}\" ;;\n"
          "  esac\n"
          "done\n"
          "printf '{\"event\":\"init\",\"conversation_id\":\"e2e-conv-001\",\"init\":{\"cwd\":\"%s\"}}\\n' \"$PWD\"\n"
          "printf '{\"event\":\"step_update\",\"step_update\":{\"conversation_id\":\"e2e-conv-001\",\"step_index\":2,\"state\":\"ACTIVE\",\"step_type\":\"tool\",\"tool_name\":\"run_command\"}}\\n'\n"
          "case \"$PROMPT_ARG\" in\n"
          "  *cancel_slow*)\n"
          "    sleep 30\n"
          "    exit 0\n"
          "    ;;\n"
          "esac\n"
          "if [ \"$HAS_RESUME\" = \"1\" ]; then\n"
          "  printf '{\"event\":\"result\",\"result\":{\"conversation_id\":\"e2e-conv-001\",\"status\":\"SUCCESS\",\"structured_output\":{\"summary\":\"Refined to kitten photo\",\"matches\":[{\"path\":\"pets/cats/luna_kitten.png\",\"reason\":\"Contains kitten\"}],\"actions\":[]}}}\\n'\n"
          "  exit 0\n"
          "fi\n"
          "case \"$PROMPT_ARG\" in\n"
          "  *\"Current folder only\"*)\n"
          "    printf '{\"event\":\"result\",\"result\":{\"conversation_id\":\"e2e-conv-001\",\"status\":\"SUCCESS\",\"structured_output\":{\"summary\":\"Root plus nested\",\"matches\":[{\"path\":\"readme_root.txt\",\"reason\":\"Root file\"},{\"path\":\"pets/cats/luna_kitten.png\",\"reason\":\"Nested file should be filtered\"}],\"actions\":[]}}}\\n'\n"
          "    ;;\n"
          "  *\"Restricted selection\"*)\n"
          "    printf '{\"event\":\"result\",\"result\":{\"conversation_id\":\"e2e-conv-001\",\"status\":\"SUCCESS\",\"structured_output\":{\"summary\":\"Selection check\",\"matches\":[{\"path\":\"readme_root.txt\",\"reason\":\"Selected\"},{\"path\":\"notes_root.txt\",\"reason\":\"Unselected\"}],\"actions\":[]}}}\\n'\n"
          "    ;;\n"
          "  *)\n"
          "    printf '{\"event\":\"result\",\"result\":{\"conversation_id\":\"e2e-conv-001\",\"status\":\"SUCCESS\",\"structured_output\":{\"summary\":\"Found 3 photos across folders\",\"matches\":[{\"path\":\"pets/cats/whiskers_cat.png\",\"reason\":\"Cat photo\"},{\"path\":\"pets/cats/luna_kitten.png\",\"reason\":\"Kitten photo\"},{\"path\":\"trips/europe/paris_eiffel.png\",\"reason\":\"Travel photo\"}],\"actions\":[]}}}\\n'\n"
          "    ;;\n"
          "esac\n";

    const QString mockAgyPath = createExecutableScript(m_mockBinDir.path(), QStringLiteral("agy"), mockAgyScript);
    QVERIFY(!mockAgyPath.isEmpty());

    m_originalPath = qgetenv("PATH");
    const QByteArray updatedPath = QByteArray(m_mockBinDir.path().toUtf8()).append(':').append(m_originalPath);
    qputenv("PATH", updatedPath);

    AiPanelSettings::self()->setDefaults();
    AiPanelSettings::setPreferredAgentId(QStringLiteral("agy"));
    AiPanelSettings::setRecursiveSearchDefault(true);
    AiPanelSettings::self()->save();

    m_testDir = new TestDir();
    m_testDir->createFile(QStringLiteral("readme_root.txt"), QByteArrayLiteral("Root readme"));
    m_testDir->createFile(QStringLiteral("notes_root.txt"), QByteArrayLiteral("Root notes"));
    m_testDir->createFile(QStringLiteral("pets/cats/whiskers_cat.png"), makeMinimalPng());
    m_testDir->createFile(QStringLiteral("pets/cats/luna_kitten.png"), makeMinimalPng());
    m_testDir->createFile(QStringLiteral("trips/europe/paris_eiffel.png"), makeMinimalPng());

    m_mainWindow = new DolphinMainWindow();
    m_mainWindow->openDirectories({m_testDir->url()}, false);
    m_mainWindow->resize(1000, 700);
    m_mainWindow->show();
    QVERIFY(QTest::qWaitForWindowExposed(m_mainWindow));
    QTRY_COMPARE(m_mainWindow->activeViewContainer()->view()->itemsCount(), 4);

    auto *aiDock = m_mainWindow->findChild<DolphinDockWidget *>(QStringLiteral("aiDock"));
    QVERIFY(aiDock != nullptr);
    m_aiPanel = qobject_cast<AiPanel *>(aiDock->widget());
    QVERIFY(m_aiPanel != nullptr);
}

void AiPanelE2ETest::cleanupTestCase()
{
    if (m_mainWindow) {
        if (auto *showAiAction = m_mainWindow->actionCollection()->action(QStringLiteral("show_ai_panel"))) {
            showAiAction->setChecked(false);
        }
        m_mainWindow->actionCollection()->action(KStandardAction::name(KStandardAction::Quit))->trigger();
        delete m_mainWindow;
        m_mainWindow = nullptr;
        m_aiPanel = nullptr;
    }

    delete m_testDir;
    m_testDir = nullptr;

    qputenv("PATH", m_originalPath);
}

void AiPanelE2ETest::testFullMainWindowAiSearchFlow()
{
    // 1. Toggle AI panel via show_ai_panel action (F8 shortcut) and verify focus.
    auto *showAiAction = m_mainWindow->actionCollection()->action(QStringLiteral("show_ai_panel"));
    QVERIFY(showAiAction != nullptr);
    QCOMPARE(showAiAction->shortcut(), QKeySequence(Qt::Key_F8));

    auto *aiDock = m_mainWindow->findChild<DolphinDockWidget *>(QStringLiteral("aiDock"));
    QVERIFY(aiDock != nullptr);
    if (!aiDock->isVisible()) {
        showAiAction->trigger();
    }
    QTRY_VERIFY(aiDock->isVisible());

    auto *promptInput = m_aiPanel->findChild<QPlainTextEdit *>(QStringLiteral("promptInput"));
    auto *submitButton = m_aiPanel->findChild<QPushButton *>(QStringLiteral("submitButton"));
    auto *clearResultsButton = m_aiPanel->findChild<QToolButton *>(QStringLiteral("clearResultsButton"));
    auto *agentCombo = m_aiPanel->findChild<QComboBox *>(QStringLiteral("agentComboBox"));
    auto *conversationView = m_aiPanel->findChild<QTextBrowser *>(QStringLiteral("conversationView"));
    auto *aiSearchBanner = m_mainWindow->activeViewContainer()->findChild<KMessageWidget *>(QStringLiteral("aiSearchBanner"));

    QVERIFY(promptInput && submitButton && clearResultsButton && agentCombo && conversationView && aiSearchBanner);
    QCOMPARE(m_aiPanel->selectedAgentId(), QStringLiteral("agy"));

    // 2. Turn 1: submit prompt -> streaming progress -> multi-folder virtual results in DolphinViewContainer.
    QSignalSpy progressSpy(m_aiPanel->agentRunner(), &AiAgentRunner::progressUpdated);
    QSignalSpy resultsSpy(m_aiPanel, &AiPanel::searchResultsReady);

    promptInput->setPlainText(QStringLiteral("Find all photos"));
    QVERIFY(submitButton->isEnabled());
    submitButton->click();

    QTRY_COMPARE_WITH_TIMEOUT(resultsSpy.count(), 1, 10000);
    QVERIFY(progressSpy.count() >= 1);
    QVERIFY(m_mainWindow->activeViewContainer()->isShowingAiSearchResults());
    QCOMPARE(m_mainWindow->activeViewContainer()->view()->itemsCount(), 3);
    QVERIFY(!aiSearchBanner->isHidden());
    QVERIFY(clearResultsButton->isEnabled());
    QVERIFY(conversationView->toPlainText().contains(QStringLiteral("Found 3 photos across folders")));
    QCOMPARE(m_aiPanel->agentRunner()->currentSessionId(), QStringLiteral("e2e-conv-001"));

    // 3. Turn 2: multi-turn refinement via --resume narrows virtual results to 1 item.
    resultsSpy.clear();
    promptInput->setPlainText(QStringLiteral("Only the kitten one"));
    submitButton->click();

    QTRY_COMPARE_WITH_TIMEOUT(resultsSpy.count(), 1, 10000);
    QVERIFY(m_mainWindow->activeViewContainer()->isShowingAiSearchResults());
    QCOMPARE(m_mainWindow->activeViewContainer()->view()->itemsCount(), 1);
    QVERIFY(m_mainWindow->activeViewContainer()->view()->items().first().url().toLocalFile().endsWith(QStringLiteral("luna_kitten.png")));

    // Verify the mock agy script actually received --resume e2e-conv-001.
    QFile logFile(m_argsLogPath);
    QVERIFY(logFile.open(QIODevice::ReadOnly));
    const QString logContent = QString::fromUtf8(logFile.readAll());
    QVERIFY(logContent.contains(QStringLiteral("[--resume] [e2e-conv-001]")));

    // 4. Clear results restores normal root folder listing (4 items: 2 files + 2 folders).
    clearResultsButton->click();
    QVERIFY(!m_mainWindow->activeViewContainer()->isShowingAiSearchResults());
    QVERIFY(aiSearchBanner->isHidden());
    QVERIFY(!clearResultsButton->isEnabled());
    QTRY_COMPARE(m_mainWindow->activeViewContainer()->view()->itemsCount(), 4);

    // 5. Navigating to another folder clears active AI search results.
    auto *newConvButton = m_aiPanel->findChild<QToolButton *>(QStringLiteral("newConversationButton"));
    QVERIFY(newConvButton != nullptr);
    newConvButton->click();

    resultsSpy.clear();
    promptInput->setPlainText(QStringLiteral("Find all photos again"));
    submitButton->click();
    QTRY_COMPARE_WITH_TIMEOUT(resultsSpy.count(), 1, 10000);
    QVERIFY(m_mainWindow->activeViewContainer()->isShowingAiSearchResults());

    const QUrl subUrl = QUrl::fromLocalFile(m_testDir->path() + QStringLiteral("/pets"));
    m_mainWindow->changeUrl(subUrl);
    QVERIFY(!m_mainWindow->activeViewContainer()->isShowingAiSearchResults());
    QVERIFY(!clearResultsButton->isEnabled());

    // Return to root for subsequent tests.
    m_mainWindow->changeUrl(m_testDir->url());
    QTRY_COMPARE(m_mainWindow->activeViewContainer()->view()->itemsCount(), 4);
}

void AiPanelE2ETest::testNonRecursiveAndSelectionOnlyAndCancel()
{
    auto *promptInput = m_aiPanel->findChild<QPlainTextEdit *>(QStringLiteral("promptInput"));
    auto *submitButton = m_aiPanel->findChild<QPushButton *>(QStringLiteral("submitButton"));
    auto *includeSubfoldersCheckBox = m_aiPanel->findChild<QCheckBox *>(QStringLiteral("includeSubfoldersCheckBox"));
    auto *selectionOnlyButton = m_aiPanel->findChild<QToolButton *>(QStringLiteral("selectionOnlyButton"));
    auto *newConvButton = m_aiPanel->findChild<QToolButton *>(QStringLiteral("newConversationButton"));
    QVERIFY(promptInput && submitButton && includeSubfoldersCheckBox && selectionOnlyButton && newConvButton);

    newConvButton->click();

    // 1. Non-recursive toggle: nested match returned by agent must be filtered out, leaving only readme_root.txt.
    includeSubfoldersCheckBox->setChecked(false);
    QVERIFY(!m_aiPanel->includeSubfolders());

    QSignalSpy resultsSpy(m_aiPanel, &AiPanel::searchResultsReady);
    promptInput->setPlainText(QStringLiteral("Check root only"));
    submitButton->click();
    QTRY_COMPARE_WITH_TIMEOUT(resultsSpy.count(), 1, 10000);

    QVERIFY(m_mainWindow->activeViewContainer()->isShowingAiSearchResults());
    QCOMPARE(m_mainWindow->activeViewContainer()->view()->itemsCount(), 1);
    QCOMPARE(m_mainWindow->activeViewContainer()->view()->items().first().name(), QStringLiteral("readme_root.txt"));

    m_mainWindow->activeViewContainer()->clearAiSearchResults();
    QTRY_COMPARE(m_mainWindow->activeViewContainer()->view()->itemsCount(), 4);
    includeSubfoldersCheckBox->setChecked(true);

    // 2. Selection-only chip: only selected items are returned.
    newConvButton->click();
    const QUrl readmeUrl = QUrl::fromLocalFile(m_testDir->path() + QStringLiteral("/readme_root.txt"));
    m_aiPanel->setSelection(KFileItemList{KFileItem(readmeUrl)});
    QVERIFY(selectionOnlyButton->isEnabled());
    selectionOnlyButton->setChecked(true);
    QVERIFY(m_aiPanel->restrictToSelection());

    resultsSpy.clear();
    promptInput->setPlainText(QStringLiteral("Check selected only"));
    submitButton->click();
    QTRY_COMPARE_WITH_TIMEOUT(resultsSpy.count(), 1, 10000);

    QCOMPARE(m_mainWindow->activeViewContainer()->view()->itemsCount(), 1);
    QCOMPARE(m_mainWindow->activeViewContainer()->view()->items().first().name(), QStringLiteral("readme_root.txt"));

    selectionOnlyButton->setChecked(false);
    m_aiPanel->setSelection(KFileItemList{});
    m_mainWindow->activeViewContainer()->clearAiSearchResults();
    QTRY_COMPARE(m_mainWindow->activeViewContainer()->view()->itemsCount(), 4);

    // 3. Cancel mid-flight cleanly stops a long-running search.
    newConvButton->click();
    QSignalSpy startedSpy(m_aiPanel->agentRunner(), &AiAgentRunner::started);
    QSignalSpy cancelledSpy(m_aiPanel->agentRunner(), &AiAgentRunner::cancelled);

    promptInput->setPlainText(QStringLiteral("cancel_slow operation"));
    submitButton->click();
    QTRY_COMPARE_WITH_TIMEOUT(startedSpy.count(), 1, 5000);
    QVERIFY(m_aiPanel->isRunning());

    submitButton->click(); // Clicking submit while running cancels the search
    QTRY_COMPARE_WITH_TIMEOUT(cancelledSpy.count(), 1, 10000);
    QVERIFY(!m_aiPanel->isRunning());
}

void AiPanelE2ETest::testNonLocalUrlAndSettingsPersistence()
{
    auto *nonLocalBanner = m_aiPanel->findChild<KMessageWidget *>(QStringLiteral("nonLocalBanner"));
    auto *promptInput = m_aiPanel->findChild<QPlainTextEdit *>(QStringLiteral("promptInput"));
    auto *submitButton = m_aiPanel->findChild<QPushButton *>(QStringLiteral("submitButton"));
    QVERIFY(nonLocalBanner && promptInput && submitButton);

    // 1. Non-local URL (trash:/) shows warning and disables prompt input.
    m_aiPanel->setUrl(QUrl(QStringLiteral("trash:/")));
    QVERIFY(!nonLocalBanner->isHidden());
    QVERIFY(!promptInput->isEnabled());
    QVERIFY(!submitButton->isEnabled());

    // Switching back to local folder hides warning and re-enables prompt.
    m_aiPanel->setUrl(m_testDir->url());
    QVERIFY(nonLocalBanner->isHidden());
    QVERIFY(promptInput->isEnabled());

    // 2. Settings persistence through AiPanelSettings + readSettings().
    const QString shPath = QStandardPaths::findExecutable(QStringLiteral("sh"));
    QVERIFY(!shPath.isEmpty());

    AiPanelSettings::setPreferredAgentId(QStringLiteral("custom"));
    AiPanelSettings::setRecursiveSearchDefault(false);
    AiPanelSettings::setCustomAgentCommand(shPath);
    AiPanelSettings::setCustomAgentArgs(QStringLiteral("-c 'echo {prompt}'"));
    AiPanelSettings::self()->save();

    AiPanelSettings::self()->load();
    m_aiPanel->readSettings();

    QCOMPARE(AiPanelSettings::preferredAgentId(), QStringLiteral("custom"));
    QCOMPARE(AiPanelSettings::recursiveSearchDefault(), false);
    QCOMPARE(AiPanelSettings::customAgentCommand(), shPath);
    QCOMPARE(m_aiPanel->selectedAgentId(), QStringLiteral("custom"));
    QVERIFY(!m_aiPanel->includeSubfolders());
}

int main(int argc, char *argv[])
{
    TestEnvironment::isolate();

    QApplication app(argc, argv);
    app.setAttribute(Qt::AA_Use96Dpi, true);
    QTEST_SET_MAIN_SOURCE_PATH
    AiPanelE2ETest tc;
    return QTest::qExec(&tc, argc, argv);
}

#include "aipanele2etest.moc"
