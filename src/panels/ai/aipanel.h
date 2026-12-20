/*
 * SPDX-FileCopyrightText: 2026 Dolphin Contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef AIPANEL_H
#define AIPANEL_H

#include "aiagentregistry.h"
#include "aiagentrunner.h"
#include "panels/panel.h"

#include <KFileItem>

#include <QElapsedTimer>
#include <QList>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QUrl>

#include <memory>

class KMessageWidget;
class QCheckBox;
class QComboBox;
class QHBoxLayout;
class QLabel;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QTextBrowser;
class QToolButton;
class QWidget;

/**
 * @brief Native Qt panel providing an interactive AI assistant for finding files.
 *
 * Designed primarily for Dolphin's bottom dock (similar to TerminalPanel) while
 * adapting cleanly when docked on the left or right edge. Uses AiAgentRegistry
 * and AiAgentRunner to execute headless CLI AI agents asynchronously with live
 * progress streaming and multi-turn conversation history.
 */
class AiPanel : public Panel
{
    Q_OBJECT

public:
    explicit AiPanel(QWidget *parent = nullptr);
    explicit AiPanel(std::unique_ptr<AiAgentRegistry> registry, QWidget *parent = nullptr);
    ~AiPanel() override;

    QSize sizeHint() const override;

    void focusPromptInput();
    bool isRunning() const;
    void cancelActiveSearch();

    AiAgentRegistry *agentRegistry() const;
    AiAgentRunner *agentRunner() const;

    /**
     * @brief Returns the top control bar layout for appending extension controls
     *        (such as a Settings button).
     */
    QHBoxLayout *topControlsLayout() const;

    QString selectedAgentId() const;
    void setSelectedAgentId(const QString &agentId);

    bool includeSubfolders() const;
    void setIncludeSubfolders(bool include);

    bool restrictToSelection() const;
    void setRestrictToSelection(bool restrictToSelection);

public Q_SLOTS:
    void setSelection(const KFileItemList &selection);
    void setHasActiveSearchResults(bool active);
    void readSettings() override;

Q_SIGNALS:
    void searchResultsReady(const QUrl &baseUrl, const QString &summary, const QList<QUrl> &urls);
    void clearSearchResultsRequested();
    void hideAiPanel();

protected:
    bool urlChanged() override;
    void showEvent(QShowEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;
    void changeEvent(QEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private Q_SLOTS:
    void onSubmitOrCancelClicked();
    void onNewConversationClicked();
    void onClearResultsClicked();
    void onSettingsClicked();
    void onAgentSelectionChanged(int index);
    void onIncludeSubfoldersToggled(bool checked);
    void onPromptTextChanged();
    void onHistoryAnchorClicked(const QUrl &link);
    void onRunnerStarted();
    void onRunnerProgressUpdated(const QString &statusText);
    void onRunnerFinished(const AiSearchResult &result);
    void onRunnerFailed(const QString &errorMessage, const QString &details);
    void onRunnerCancelled();
    void onElapsedTimerTick();

private:
    struct ConversationEntry {
        QString prompt;
        QString agentName;
        QUrl baseUrl;
        QString summary;
        QList<AiSearchMatch> matches;
        QString errorMessage;
        QString errorDetails;
        bool isError = false;
        bool isCancelled = false;
    };

    void setupUi();
    void refreshAgents();
    void updateUiState();
    void updatePromptInputHeight();
    void renderConversationHistory();
    void submitPrompt();
    void startProgressIndicator(const QString &initialStatus);
    void stopProgressIndicator();

    bool isLocalFolder() const;
    bool hasAvailableAgent() const;
    bool canSubmit() const;
    AiAgentAdapter *currentAdapter() const;

    std::unique_ptr<AiAgentRegistry> m_registry;
    AiAgentRunner *m_runner = nullptr;

    // Top controls
    QHBoxLayout *m_topControlsLayout = nullptr;
    QComboBox *m_agentComboBox = nullptr;
    QCheckBox *m_includeSubfoldersCheckBox = nullptr;
    QToolButton *m_selectionOnlyButton = nullptr;
    QToolButton *m_newConversationButton = nullptr;
    QToolButton *m_clearResultsButton = nullptr;
    QToolButton *m_settingsButton = nullptr;

    // Banners
    KMessageWidget *m_nonLocalBanner = nullptr;
    KMessageWidget *m_noAgentBanner = nullptr;

    // Conversation & live progress
    QTextBrowser *m_conversationView = nullptr;
    QWidget *m_progressWidget = nullptr;
    QProgressBar *m_progressBar = nullptr;
    QLabel *m_progressLabel = nullptr;
    QLabel *m_elapsedLabel = nullptr;

    // Prompt input
    QPlainTextEdit *m_promptInput = nullptr;
    QPushButton *m_submitButton = nullptr;

    // State
    QString m_lastLocalDir;
    QString m_lastSelectedAgentId;
    QStringList m_selectedLocalPaths;
    bool m_hasActiveSearchResults = false;

    QString m_activePrompt;
    QString m_activeAgentName;
    QUrl m_activeBaseUrl;

    QList<ConversationEntry> m_history;

    QTimer m_elapsedTimer;
    QElapsedTimer m_elapsedClock;
};

#endif // AIPANEL_H
