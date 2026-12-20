/*
 * SPDX-FileCopyrightText: 2026 Dolphin Contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef AIAGENTRUNNER_H
#define AIAGENTRUNNER_H

#include "aiagentadapter.h"
#include "aiagenttypes.h"
#include "aicontactsheetgenerator.h"

#include <QByteArray>
#include <QElapsedTimer>
#include <QFutureWatcher>
#include <QList>
#include <QMetaType>
#include <QObject>
#include <QProcess>
#include <QString>
#include <QTemporaryDir>
#include <QTimer>

#include <atomic>
#include <memory>

Q_DECLARE_METATYPE(AiSearchResult)

/**
 * @brief Asynchronous executor for headless AI CLI agents.
 *
 * Runs an AiAgentAdapter invocation via QProcess without blocking the Qt event
 * loop, incrementally reassembles NDJSON stdout lines across chunk boundaries,
 * emits real-time progress updates, manages multi-turn session continuity, and
 * supports clean cancellation and optional execution timeouts.
 *
 * Only one run can be active per AiAgentRunner instance at a time; calling
 * startSearch() while isRunning() is true is rejected and returns false.
 */
class AiAgentRunner : public QObject
{
    Q_OBJECT

public:
    explicit AiAgentRunner(QObject *parent = nullptr);
    ~AiAgentRunner() override;

    /**
     * @brief Returns true if an agent process is currently starting or running.
     */
    bool isRunning() const;

    /**
     * @brief Sets an optional hard timeout in milliseconds (0 disables timeout).
     */
    void setTimeoutMs(int timeoutMs);
    int timeoutMs() const;

    /**
     * @brief Enables or disables automatic photo contact sheet pre-generation (default: true).
     */
    void setContactSheetsEnabled(bool enabled);
    bool contactSheetsEnabled() const;

    /**
     * @brief Starts an asynchronous AI search using the given adapter and request.
     *
     * Automatically populates sessionId (when adapter->supportsSessionResume()
     * is true and request.sessionId is empty) and conversationHistory from the
     * runner's multi-turn state.
     *
     * @return true if the process was launched; false if a run is already in
     *         progress (no signals emitted) or if adapter/program is invalid
     *         (emits failed()).
     */
    bool startSearch(const AiAgentAdapter *adapter, const AiSearchRequest &request);

    /**
     * @brief Cancels the active agent process, if any.
     *
     * Sends terminate() and escalates to kill() after a short grace period.
     * Emits cancelled() once the process exits and never emits a spurious
     * failed() signal.
     */
    void cancel();

    /**
     * @brief Clears the stored session ID and multi-turn conversation history.
     */
    void resetSession();

    QString currentSessionId() const;
    QList<AiConversationTurn> conversationHistory() const;

Q_SIGNALS:
    void started();
    void progressUpdated(const QString &statusText);
    void finished(const AiSearchResult &result);
    void failed(const QString &errorMessage, const QString &details);
    void cancelled();

private Q_SLOTS:
    void onContactSheetsReady();
    void onProcessStarted();
    void onReadyReadStandardOutput();
    void onReadyReadStandardError();
    void onProcessErrorOccurred(QProcess::ProcessError error);
    void onProcessFinished(int exitCode, QProcess::ExitStatus exitStatus);
    void onTimeout();
    void onKillTimeout();

private:
    void launchProcess();
    void applyContactSheetResultToActiveRequest(const AiContactSheetGenerator::Result &result);
    bool matchesContactSheetCache(const AiSearchRequest &request) const;
    void clearContactSheetCache();
    void processStdoutLine(const QByteArray &line);
    void cleanupRun();
    QString buildErrorDetails(int exitCode, QProcess::ExitStatus exitStatus, const QString &stderrText, const QByteArray &rawStdout) const;

    QProcess *m_process = nullptr;
    QFutureWatcher<AiContactSheetGenerator::Result> m_contactSheetWatcher;
    std::shared_ptr<std::atomic<bool>> m_contactSheetCancelFlag;
    std::unique_ptr<QTemporaryDir> m_pendingContactSheetTempDir;
    bool m_generatingContactSheets = false;

    // Session-scoped contact sheet cache (reused across multi-turn refinements)
    bool m_contactSheetsEnabled = true;
    bool m_hasContactSheetCache = false;
    QString m_cachedContactSheetDirKey;
    bool m_cachedContactSheetRecursive = true;
    QStringList m_cachedContactSheetSelectedFiles;
    std::unique_ptr<QTemporaryDir> m_cachedContactSheetTempDir;
    AiContactSheetGenerator::Result m_cachedContactSheetResult;

    QTimer m_timeoutTimer;
    QTimer m_killTimer;
    QElapsedTimer m_runElapsedTimer;
    QElapsedTimer m_contactSheetElapsedTimer;

    int m_timeoutMs = 0;

    // Active run state
    bool m_running = false;
    bool m_cancelled = false;
    bool m_timedOut = false;
    const AiAgentAdapter *m_activeAdapter = nullptr;
    AiSearchRequest m_activeRequest;
    QString m_activeProgram;
    QByteArray m_activeStdinData;

    QByteArray m_stdoutBuffer;
    QByteArray m_rawStdout;
    QByteArray m_stderrBuffer;

    QString m_accumulatedPartialText;
    QString m_finalResultText;
    bool m_hasFinalResult = false;
    QString m_streamErrorMessage;

    // Multi-turn session state
    QString m_currentSessionId;
    QList<AiConversationTurn> m_conversationHistory;
};

#endif // AIAGENTRUNNER_H
