/*
 * SPDX-FileCopyrightText: 2026 Dolphin Contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "aipanel.h"

#include "aiagentsettingsdialog.h"
#include "aipaneldebug.h"
#include "dolphin_aipanelsettings.h"

#include <KColorScheme>
#include <KLocalizedString>
#include <KMessageWidget>

#include <QCheckBox>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QDir>
#include <QEvent>
#include <QHBoxLayout>
#include <QIcon>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollBar>
#include <QShowEvent>
#include <QTextBrowser>
#include <QToolButton>
#include <QVBoxLayout>

namespace
{
constexpr int MaxDisplayedMatchesPerTurn = 5;

QString formatElapsedSeconds(qint64 seconds)
{
    if (seconds < 0) {
        seconds = 0;
    }
    if (seconds < 60) {
        return i18nc("@info:progress elapsed time in seconds", "%1s", seconds);
    }
    const qint64 minutes = seconds / 60;
    const qint64 remainingSeconds = seconds % 60;
    return i18nc("@info:progress elapsed time in minutes and seconds", "%1m %2s", minutes, remainingSeconds);
}

QString relativeOrBaseName(const QString &filePath, const QUrl &baseUrl)
{
    if (baseUrl.isLocalFile()) {
        const QDir baseDir(baseUrl.toLocalFile());
        const QString rel = baseDir.relativeFilePath(filePath);
        if (!rel.isEmpty() && !rel.startsWith(QLatin1String(".."))) {
            return rel;
        }
    }
    return filePath;
}
} // namespace

AiPanel::AiPanel(QWidget *parent)
    : AiPanel(std::make_unique<AiAgentRegistry>(), parent)
{
}

AiPanel::AiPanel(std::unique_ptr<AiAgentRegistry> registry, QWidget *parent)
    : Panel(parent)
    , m_registry(registry ? std::move(registry) : std::make_unique<AiAgentRegistry>())
    , m_runner(new AiAgentRunner(this))
{
    m_elapsedTimer.setInterval(1000);
    connect(&m_elapsedTimer, &QTimer::timeout, this, &AiPanel::onElapsedTimerTick);

    connect(m_runner, &AiAgentRunner::started, this, &AiPanel::onRunnerStarted);
    connect(m_runner, &AiAgentRunner::progressUpdated, this, &AiPanel::onRunnerProgressUpdated);
    connect(m_runner, &AiAgentRunner::finished, this, &AiPanel::onRunnerFinished);
    connect(m_runner, &AiAgentRunner::failed, this, &AiPanel::onRunnerFailed);
    connect(m_runner, &AiAgentRunner::cancelled, this, &AiPanel::onRunnerCancelled);

    setupUi();
    readSettings();
    renderConversationHistory();
}

AiPanel::~AiPanel()
{
    if (m_runner && m_runner->isRunning()) {
        m_runner->cancel();
    }
}

QSize AiPanel::sizeHint() const
{
    return QSize(360, 220);
}

void AiPanel::focusPromptInput()
{
    if (m_promptInput && m_promptInput->isEnabled()) {
        m_promptInput->setFocus(Qt::OtherFocusReason);
    }
}

bool AiPanel::isRunning() const
{
    return m_runner && m_runner->isRunning();
}

void AiPanel::cancelActiveSearch()
{
    if (m_runner && m_runner->isRunning()) {
        m_progressLabel->setText(i18nc("@info:progress", "Cancelling…"));
        m_runner->cancel();
    }
}

AiAgentRegistry *AiPanel::agentRegistry() const
{
    return m_registry.get();
}

AiAgentRunner *AiPanel::agentRunner() const
{
    return m_runner;
}

QHBoxLayout *AiPanel::topControlsLayout() const
{
    return m_topControlsLayout;
}

QString AiPanel::selectedAgentId() const
{
    if (!m_agentComboBox || m_agentComboBox->currentIndex() < 0) {
        return {};
    }
    return m_agentComboBox->currentData().toString();
}

void AiPanel::setSelectedAgentId(const QString &agentId)
{
    if (!m_agentComboBox) {
        return;
    }
    const int idx = m_agentComboBox->findData(agentId);
    if (idx >= 0) {
        m_agentComboBox->setCurrentIndex(idx);
    }
}

bool AiPanel::includeSubfolders() const
{
    return m_includeSubfoldersCheckBox && m_includeSubfoldersCheckBox->isChecked();
}

void AiPanel::setIncludeSubfolders(bool include)
{
    if (m_includeSubfoldersCheckBox) {
        m_includeSubfoldersCheckBox->setChecked(include);
    }
}

bool AiPanel::restrictToSelection() const
{
    return !m_selectedLocalPaths.isEmpty() && m_selectionOnlyButton && m_selectionOnlyButton->isChecked();
}

void AiPanel::setRestrictToSelection(bool restrictToSelection)
{
    if (m_selectionOnlyButton && !m_selectedLocalPaths.isEmpty()) {
        m_selectionOnlyButton->setChecked(restrictToSelection);
    }
}

void AiPanel::setSelection(const KFileItemList &selection)
{
    QStringList localPaths;
    localPaths.reserve(selection.size());

    for (const KFileItem &item : selection) {
        if (item.isNull()) {
            continue;
        }
        QString localPath;
        if (item.isLocalFile()) {
            localPath = item.localPath();
        } else if (item.url().isLocalFile()) {
            localPath = item.url().toLocalFile();
        }
        if (!localPath.isEmpty()) {
            localPaths.append(QDir::cleanPath(localPath));
        }
    }

    m_selectedLocalPaths = localPaths;

    if (m_selectedLocalPaths.isEmpty()) {
        m_selectionOnlyButton->setChecked(false);
        m_selectionOnlyButton->setVisible(false);
    } else {
        m_selectionOnlyButton->setText(i18ncp("@action:button", "Selection only (%1)", "Selection only (%1)", m_selectedLocalPaths.size()));
        m_selectionOnlyButton->setVisible(true);
    }
}

void AiPanel::setHasActiveSearchResults(bool active)
{
    if (m_hasActiveSearchResults == active) {
        return;
    }
    m_hasActiveSearchResults = active;
    updateUiState();
}

void AiPanel::readSettings()
{
    if (m_registry) {
        m_registry->setCustomCliConfig(AiPanelSettings::customAgentCommand(), AiPanelSettings::customAgentArgs());
        m_registry->redetect();
    }

    if (m_runner) {
        const int timeoutSeconds = qMax(0, AiPanelSettings::timeoutSeconds());
        m_runner->setTimeoutMs(timeoutSeconds * 1000);
    }

    if (m_includeSubfoldersCheckBox) {
        const QSignalBlocker blocker(m_includeSubfoldersCheckBox);
        m_includeSubfoldersCheckBox->setChecked(AiPanelSettings::recursiveSearchDefault());
    }

    refreshAgents();

    const QString preferredId = AiPanelSettings::preferredAgentId().trimmed();
    if (!preferredId.isEmpty() && m_agentComboBox) {
        const int idx = m_agentComboBox->findData(preferredId);
        if (idx >= 0) {
            const QSignalBlocker blocker(m_agentComboBox);
            m_agentComboBox->setCurrentIndex(idx);
            m_lastSelectedAgentId = preferredId;
        }
    }

    updateUiState();
}

bool AiPanel::urlChanged()
{
    if (url().isValid() && url().isLocalFile()) {
        const QString newLocalDir = QDir::cleanPath(url().toLocalFile());
        if (!m_lastLocalDir.isEmpty() && m_lastLocalDir != newLocalDir) {
            if (m_runner && !m_runner->isRunning()) {
                m_runner->resetSession();
            }
            m_selectedLocalPaths.clear();
            if (m_selectionOnlyButton) {
                m_selectionOnlyButton->setChecked(false);
                m_selectionOnlyButton->setVisible(false);
            }
            m_hasActiveSearchResults = false;
        }
        m_lastLocalDir = newLocalDir;
    } else {
        m_hasActiveSearchResults = false;
    }

    updateUiState();
    return true;
}

void AiPanel::showEvent(QShowEvent *event)
{
    Panel::showEvent(event);
    if (!event->spontaneous()) {
        focusPromptInput();
    }
}

void AiPanel::contextMenuEvent(QContextMenuEvent *event)
{
    QMenu menu(this);
    const QList<QAction *> actions = customContextMenuActions();
    for (QAction *action : actions) {
        menu.addAction(action);
    }

    if (!menu.isEmpty()) {
        menu.exec(event->globalPos());
        event->accept();
        return;
    }

    Panel::contextMenuEvent(event);
}

void AiPanel::changeEvent(QEvent *event)
{
    Panel::changeEvent(event);
    if (event->type() == QEvent::PaletteChange) {
        renderConversationHistory();
    }
}

bool AiPanel::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_promptInput && event->type() == QEvent::KeyPress) {
        auto *keyEvent = static_cast<QKeyEvent *>(event);
        const int key = keyEvent->key();
        const Qt::KeyboardModifiers modifiers = keyEvent->modifiers();

        if (key == Qt::Key_Return || key == Qt::Key_Enter) {
            if (modifiers & Qt::ShiftModifier) {
                return false;
            }
            if (!isRunning() && canSubmit() && !m_promptInput->toPlainText().trimmed().isEmpty()) {
                submitPrompt();
            }
            return true;
        }

        if (key == Qt::Key_Escape) {
            if (isRunning()) {
                cancelActiveSearch();
            } else {
                m_promptInput->clearFocus();
            }
            return true;
        }
    }

    return Panel::eventFilter(watched, event);
}

void AiPanel::setupUi()
{
    auto *mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(6, 6, 6, 6);
    mainLayout->setSpacing(6);

    // 1. Compact top control bar
    m_topControlsLayout = new QHBoxLayout();
    m_topControlsLayout->setContentsMargins(0, 0, 0, 0);
    m_topControlsLayout->setSpacing(6);

    m_agentComboBox = new QComboBox(this);
    m_agentComboBox->setObjectName(QStringLiteral("agentComboBox"));
    m_agentComboBox->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_agentComboBox->setMinimumContentsLength(8);
    m_agentComboBox->setToolTip(i18nc("@info:tooltip", "Select the CLI AI agent used to search files"));
    connect(m_agentComboBox, &QComboBox::currentIndexChanged, this, &AiPanel::onAgentSelectionChanged);
    m_topControlsLayout->addWidget(m_agentComboBox);

    m_includeSubfoldersCheckBox = new QCheckBox(i18nc("@option:check", "Include subfolders"), this);
    m_includeSubfoldersCheckBox->setObjectName(QStringLiteral("includeSubfoldersCheckBox"));
    m_includeSubfoldersCheckBox->setChecked(true);
    m_includeSubfoldersCheckBox->setToolTip(i18nc("@info:tooltip", "Search inside subfolders of the current directory"));
    connect(m_includeSubfoldersCheckBox, &QCheckBox::toggled, this, &AiPanel::onIncludeSubfoldersToggled);
    m_topControlsLayout->addWidget(m_includeSubfoldersCheckBox);

    m_selectionOnlyButton = new QToolButton(this);
    m_selectionOnlyButton->setObjectName(QStringLiteral("selectionOnlyButton"));
    m_selectionOnlyButton->setCheckable(true);
    m_selectionOnlyButton->setChecked(false);
    m_selectionOnlyButton->setVisible(false);
    m_selectionOnlyButton->setAutoRaise(false);
    m_selectionOnlyButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_selectionOnlyButton->setIcon(QIcon::fromTheme(QStringLiteral("edit-select")));
    m_selectionOnlyButton->setToolTip(i18nc("@info:tooltip", "Restrict the AI search to the currently selected items"));
    m_topControlsLayout->addWidget(m_selectionOnlyButton);

    m_topControlsLayout->addStretch(1);

    m_newConversationButton = new QToolButton(this);
    m_newConversationButton->setObjectName(QStringLiteral("newConversationButton"));
    m_newConversationButton->setIcon(QIcon::fromTheme(QStringLiteral("document-new")));
    m_newConversationButton->setText(i18nc("@action:button", "New conversation"));
    m_newConversationButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_newConversationButton->setAutoRaise(true);
    m_newConversationButton->setToolTip(i18nc("@info:tooltip", "Start a new conversation and clear the chat history"));
    connect(m_newConversationButton, &QToolButton::clicked, this, &AiPanel::onNewConversationClicked);
    m_topControlsLayout->addWidget(m_newConversationButton);

    m_clearResultsButton = new QToolButton(this);
    m_clearResultsButton->setObjectName(QStringLiteral("clearResultsButton"));
    m_clearResultsButton->setIcon(QIcon::fromTheme(QStringLiteral("edit-clear")));
    m_clearResultsButton->setText(i18nc("@action:button", "Clear results"));
    m_clearResultsButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_clearResultsButton->setAutoRaise(true);
    m_clearResultsButton->setEnabled(false);
    m_clearResultsButton->setToolTip(i18nc("@info:tooltip", "Return to the normal folder view and clear AI search results"));
    connect(m_clearResultsButton, &QToolButton::clicked, this, &AiPanel::onClearResultsClicked);
    m_topControlsLayout->addWidget(m_clearResultsButton);

    m_settingsButton = new QToolButton(this);
    m_settingsButton->setObjectName(QStringLiteral("settingsButton"));
    m_settingsButton->setIcon(QIcon::fromTheme(QStringLiteral("configure")));
    m_settingsButton->setAutoRaise(true);
    m_settingsButton->setToolTip(i18nc("@info:tooltip", "Configure AI agents…"));
    connect(m_settingsButton, &QToolButton::clicked, this, &AiPanel::onSettingsClicked);
    m_topControlsLayout->addWidget(m_settingsButton);

    mainLayout->addLayout(m_topControlsLayout);

    // 2. Warning / status banners
    m_nonLocalBanner = new KMessageWidget(this);
    m_nonLocalBanner->setObjectName(QStringLiteral("nonLocalBanner"));
    m_nonLocalBanner->setMessageType(KMessageWidget::Warning);
    m_nonLocalBanner->setCloseButtonVisible(false);
    m_nonLocalBanner->setWordWrap(true);
    m_nonLocalBanner->setText(i18nc("@info", "AI search currently supports local folders only. Navigate to a local folder to use the AI assistant."));
    m_nonLocalBanner->setVisible(false);
    mainLayout->addWidget(m_nonLocalBanner);

    m_noAgentBanner = new KMessageWidget(this);
    m_noAgentBanner->setObjectName(QStringLiteral("noAgentBanner"));
    m_noAgentBanner->setMessageType(KMessageWidget::Warning);
    m_noAgentBanner->setCloseButtonVisible(false);
    m_noAgentBanner->setWordWrap(true);
    m_noAgentBanner->setText(
        i18nc("@info", "No supported AI CLI agent was detected. Install agy, claude, codex, gemini, or opencode, or configure a custom CLI command."));
    m_noAgentBanner->setVisible(false);
    mainLayout->addWidget(m_noAgentBanner);

    // 3. Conversation history view
    m_conversationView = new QTextBrowser(this);
    m_conversationView->setObjectName(QStringLiteral("conversationView"));
    m_conversationView->setOpenLinks(false);
    m_conversationView->setOpenExternalLinks(false);
    m_conversationView->setReadOnly(true);
    m_conversationView->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    connect(m_conversationView, &QTextBrowser::anchorClicked, this, &AiPanel::onHistoryAnchorClicked);
    mainLayout->addWidget(m_conversationView, 1);

    // 4. Live progress strip
    m_progressWidget = new QWidget(this);
    m_progressWidget->setObjectName(QStringLiteral("progressWidget"));
    m_progressWidget->setVisible(false);

    auto *progressLayout = new QVBoxLayout(m_progressWidget);
    progressLayout->setContentsMargins(0, 0, 0, 0);
    progressLayout->setSpacing(3);

    m_progressBar = new QProgressBar(m_progressWidget);
    m_progressBar->setObjectName(QStringLiteral("progressBar"));
    m_progressBar->setRange(0, 0);
    m_progressBar->setTextVisible(false);
    m_progressBar->setMaximumHeight(4);
    progressLayout->addWidget(m_progressBar);

    auto *progressInfoLayout = new QHBoxLayout();
    progressInfoLayout->setContentsMargins(0, 0, 0, 0);
    progressInfoLayout->setSpacing(8);

    m_progressLabel = new QLabel(m_progressWidget);
    m_progressLabel->setObjectName(QStringLiteral("progressLabel"));
    m_progressLabel->setWordWrap(false);
    m_progressLabel->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    progressInfoLayout->addWidget(m_progressLabel, 1);

    m_elapsedLabel = new QLabel(m_progressWidget);
    m_elapsedLabel->setObjectName(QStringLiteral("elapsedLabel"));
    m_elapsedLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    progressInfoLayout->addWidget(m_elapsedLabel);

    progressLayout->addLayout(progressInfoLayout);
    mainLayout->addWidget(m_progressWidget);

    // 5. Prompt input bar (bottom)
    auto *inputLayout = new QHBoxLayout();
    inputLayout->setContentsMargins(0, 0, 0, 0);
    inputLayout->setSpacing(6);

    m_promptInput = new QPlainTextEdit(this);
    m_promptInput->setObjectName(QStringLiteral("promptInput"));
    m_promptInput->setPlaceholderText(i18nc("@info:placeholder", "Ask AI to find files (e.g., photos from Europe trip, cat photos)…"));
    m_promptInput->setTabChangesFocus(true);
    m_promptInput->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    m_promptInput->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_promptInput->installEventFilter(this);
    connect(m_promptInput, &QPlainTextEdit::textChanged, this, &AiPanel::onPromptTextChanged);
    updatePromptInputHeight();
    inputLayout->addWidget(m_promptInput, 1);

    m_submitButton = new QPushButton(QIcon::fromTheme(QStringLiteral("edit-find")), i18nc("@action:button", "Search"), this);
    m_submitButton->setObjectName(QStringLiteral("submitButton"));
    m_submitButton->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    connect(m_submitButton, &QPushButton::clicked, this, &AiPanel::onSubmitOrCancelClicked);
    inputLayout->addWidget(m_submitButton, 0, Qt::AlignBottom);

    mainLayout->addLayout(inputLayout);
}

void AiPanel::refreshAgents()
{
    if (!m_agentComboBox || !m_registry) {
        return;
    }

    const QString previousId = selectedAgentId().isEmpty() ? m_lastSelectedAgentId : selectedAgentId();
    const QList<AiAgentAdapter *> available = m_registry->availableAdapters();

    const QSignalBlocker blocker(m_agentComboBox);
    m_agentComboBox->clear();

    if (available.isEmpty()) {
        m_agentComboBox->addItem(i18nc("@item:inlistbox", "No AI agent found"), QString());
        m_lastSelectedAgentId.clear();
        return;
    }

    int targetIndex = 0;
    const AiAgentAdapter *defaultAdapter = m_registry->defaultAdapter();

    for (int i = 0; i < available.size(); ++i) {
        AiAgentAdapter *adapter = available.at(i);
        m_agentComboBox->addItem(adapter->displayName(), adapter->id());
        if (!previousId.isEmpty() && adapter->id() == previousId) {
            targetIndex = i;
        } else if (previousId.isEmpty() && defaultAdapter && adapter->id() == defaultAdapter->id()) {
            targetIndex = i;
        }
    }

    m_agentComboBox->setCurrentIndex(targetIndex);
    m_lastSelectedAgentId = m_agentComboBox->currentData().toString();
}

void AiPanel::updateUiState()
{
    const bool running = isRunning();
    const bool local = isLocalFolder();
    const bool hasAgent = hasAvailableAgent();
    const bool submittable = canSubmit();

    const bool showNonLocalWarning = url().isValid() && !local;
    m_nonLocalBanner->setVisible(showNonLocalWarning);
    m_noAgentBanner->setVisible(!hasAgent);

    m_agentComboBox->setEnabled(!running && hasAgent);
    m_includeSubfoldersCheckBox->setEnabled(!running);
    m_selectionOnlyButton->setEnabled(!running);
    m_newConversationButton->setEnabled(!running);
    m_clearResultsButton->setEnabled(m_hasActiveSearchResults);
    if (m_settingsButton) {
        m_settingsButton->setEnabled(!running);
    }

    m_promptInput->setEnabled(!running && submittable);

    if (running) {
        m_submitButton->setText(i18nc("@action:button", "Cancel"));
        m_submitButton->setIcon(QIcon::fromTheme(QStringLiteral("process-stop")));
        m_submitButton->setEnabled(true);
    } else {
        m_submitButton->setText(i18nc("@action:button", "Search"));
        m_submitButton->setIcon(QIcon::fromTheme(QStringLiteral("edit-find")));
        m_submitButton->setEnabled(submittable && !m_promptInput->toPlainText().trimmed().isEmpty());
    }
}

void AiPanel::updatePromptInputHeight()
{
    if (!m_promptInput) {
        return;
    }

    const int lineHeight = m_promptInput->fontMetrics().lineSpacing();
    const int frameAndMargins = m_promptInput->frameWidth() * 2 + 12;
    const int blockCount = qBound(1, m_promptInput->document()->blockCount(), 3);
    const int targetHeight = blockCount * lineHeight + frameAndMargins;
    m_promptInput->setFixedHeight(targetHeight);
}

void AiPanel::renderConversationHistory()
{
    if (!m_conversationView) {
        return;
    }

    const KColorScheme viewScheme(QPalette::Active, KColorScheme::View);
    const QString mutedColor = viewScheme.foreground(KColorScheme::InactiveText).color().name();
    const QString errorColor = viewScheme.foreground(KColorScheme::NegativeText).color().name();
    const QString separatorColor = palette().color(QPalette::Mid).name();

    if (m_history.isEmpty()) {
        const QString emptyHtml = QStringLiteral("<div style=\"color:%1; padding:8px;\">%2</div>")
                                      .arg(mutedColor,
                                           i18nc("@info",
                                                 "Describe the files you are looking for in the current folder. "
                                                 "Press Enter to search, or Shift+Enter for a new line.")
                                               .toHtmlEscaped());
        m_conversationView->setHtml(emptyHtml);
        return;
    }

    QString html;
    for (int i = 0; i < m_history.size(); ++i) {
        const ConversationEntry &entry = m_history.at(i);

        if (i > 0) {
            html += QStringLiteral("<hr style=\"border:0; border-top:1px solid %1; margin:8px 0;\"/>").arg(separatorColor);
        }

        // User turn
        html += QStringLiteral("<div style=\"margin-bottom:4px;\"><b>%1</b> %2</div>")
                    .arg(i18nc("@label user message prefix", "You:").toHtmlEscaped(),
                         entry.prompt.toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br/>")));

        // Agent response
        const QString agentPrefix =
            entry.agentName.isEmpty() ? i18nc("@label default AI message prefix", "AI:") : i18nc("@label AI agent message prefix", "%1:", entry.agentName);

        if (entry.isCancelled) {
            html += QStringLiteral("<div style=\"color:%1; font-style:italic;\"><b>%2</b> %3</div>")
                        .arg(mutedColor, agentPrefix.toHtmlEscaped(), i18nc("@info", "Search cancelled.").toHtmlEscaped());
            continue;
        }

        if (entry.isError) {
            html +=
                QStringLiteral("<div style=\"color:%1;\"><b>%2</b> %3</div>").arg(errorColor, agentPrefix.toHtmlEscaped(), entry.errorMessage.toHtmlEscaped());
            if (!entry.errorDetails.isEmpty() && entry.errorDetails != entry.errorMessage) {
                html += QStringLiteral("<div style=\"color:%1; font-size:small; margin-top:2px;\">%2</div>")
                            .arg(mutedColor, entry.errorDetails.toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br/>")));
            }
            continue;
        }

        const QString summaryText = entry.summary.isEmpty() ? i18nc("@info", "Search completed.") : entry.summary;
        html += QStringLiteral("<div><b>%1</b> %2</div>").arg(agentPrefix.toHtmlEscaped(), summaryText.toHtmlEscaped());

        const int matchCount = entry.matches.size();
        if (matchCount == 0) {
            html +=
                QStringLiteral("<div style=\"color:%1; margin-top:2px;\">%2</div>").arg(mutedColor, i18nc("@info", "No matching files found.").toHtmlEscaped());
        } else {
            const QString countText = i18ncp("@info", "%1 matching item", "%1 matching items", matchCount);
            const QString applyLink =
                QStringLiteral("<a href=\"dolphin-ai://apply-turn/%1\">%2</a>").arg(i).arg(i18nc("@action:inmenu", "Show in view").toHtmlEscaped());
            html += QStringLiteral("<div style=\"margin-top:2px;\"><span style=\"color:%1;\">%2</span> &middot; %3</div>")
                        .arg(mutedColor, countText.toHtmlEscaped(), applyLink);

            html += QStringLiteral("<ul style=\"margin:4px 0 2px 16px; padding:0;\">");
            const int displayCount = qMin(matchCount, MaxDisplayedMatchesPerTurn);
            for (int m = 0; m < displayCount; ++m) {
                const AiSearchMatch &match = entry.matches.at(m);
                const QString displayPath = relativeOrBaseName(match.path, entry.baseUrl);
                if (match.reason.isEmpty()) {
                    html += QStringLiteral("<li>%1</li>").arg(displayPath.toHtmlEscaped());
                } else {
                    html += QStringLiteral("<li>%1 <span style=\"color:%2;\">— %3</span></li>")
                                .arg(displayPath.toHtmlEscaped(), mutedColor, match.reason.toHtmlEscaped());
                }
            }
            if (matchCount > displayCount) {
                html += QStringLiteral("<li style=\"color:%1;\">%2</li>")
                            .arg(mutedColor, i18ncp("@info", "… and %1 more item", "… and %1 more items", matchCount - displayCount).toHtmlEscaped());
            }
            html += QStringLiteral("</ul>");
        }
    }

    m_conversationView->setHtml(html);
    if (QScrollBar *vbar = m_conversationView->verticalScrollBar()) {
        vbar->setValue(vbar->maximum());
    }
}

void AiPanel::submitPrompt()
{
    if (isRunning() || !canSubmit()) {
        return;
    }

    const QString promptText = m_promptInput->toPlainText().trimmed();
    if (promptText.isEmpty()) {
        return;
    }

    AiAgentAdapter *adapter = currentAdapter();
    if (!adapter) {
        updateUiState();
        return;
    }

    AiSearchRequest request;
    request.prompt = promptText;
    request.workingDirectory = QDir::cleanPath(url().toLocalFile());
    request.recursive = includeSubfolders();
    if (restrictToSelection()) {
        request.selectedFiles = m_selectedLocalPaths;
    }

    m_activePrompt = promptText;
    m_activeAgentName = adapter->displayName();
    m_activeBaseUrl = url();

    m_promptInput->clear();
    startProgressIndicator(i18nc("@info:progress", "Starting %1…", adapter->displayName()));

    if (!m_runner->startSearch(adapter, request)) {
        stopProgressIndicator();
    }

    updateUiState();
}

void AiPanel::startProgressIndicator(const QString &initialStatus)
{
    m_progressLabel->setText(initialStatus);
    m_elapsedClock.restart();
    m_elapsedLabel->setText(formatElapsedSeconds(0));
    m_progressWidget->setVisible(true);
    m_elapsedTimer.start();
}

void AiPanel::stopProgressIndicator()
{
    m_elapsedTimer.stop();
    m_progressWidget->setVisible(false);
}

bool AiPanel::isLocalFolder() const
{
    return url().isValid() && url().isLocalFile();
}

bool AiPanel::hasAvailableAgent() const
{
    return m_registry && !m_registry->availableAdapters().isEmpty();
}

bool AiPanel::canSubmit() const
{
    return isLocalFolder() && hasAvailableAgent();
}

AiAgentAdapter *AiPanel::currentAdapter() const
{
    if (!m_registry) {
        return nullptr;
    }
    const QString id = selectedAgentId();
    if (id.isEmpty()) {
        return nullptr;
    }
    AiAgentAdapter *adapter = m_registry->adapterById(id);
    if (adapter && adapter->isAvailable()) {
        return adapter;
    }
    return nullptr;
}

void AiPanel::onSubmitOrCancelClicked()
{
    if (isRunning()) {
        cancelActiveSearch();
    } else {
        submitPrompt();
    }
}

void AiPanel::onNewConversationClicked()
{
    if (isRunning()) {
        return;
    }

    m_runner->resetSession();
    m_history.clear();
    renderConversationHistory();
    updateUiState();
    focusPromptInput();
}

void AiPanel::onClearResultsClicked()
{
    if (!m_hasActiveSearchResults) {
        return;
    }
    Q_EMIT clearSearchResultsRequested();
}

void AiPanel::onSettingsClicked()
{
    if (isRunning()) {
        return;
    }

    AiAgentSettingsDialog dialog(m_registry.get(), this);
    if (dialog.exec() == QDialog::Accepted) {
        readSettings();
    } else {
        refreshAgents();
        updateUiState();
    }
}

void AiPanel::onAgentSelectionChanged(int index)
{
    Q_UNUSED(index)
    const QString newId = selectedAgentId();
    if (newId != m_lastSelectedAgentId) {
        m_lastSelectedAgentId = newId;
        if (!newId.isEmpty()) {
            AiPanelSettings::setPreferredAgentId(newId);
            AiPanelSettings::self()->save();
        }
        if (m_runner && !m_runner->isRunning()) {
            m_runner->resetSession();
        }
    }
    updateUiState();
}

void AiPanel::onIncludeSubfoldersToggled(bool checked)
{
    AiPanelSettings::setRecursiveSearchDefault(checked);
    AiPanelSettings::self()->save();
}

void AiPanel::onPromptTextChanged()
{
    updatePromptInputHeight();
    updateUiState();
}

void AiPanel::onHistoryAnchorClicked(const QUrl &link)
{
    if (link.scheme() != QLatin1String("dolphin-ai") || link.host() != QLatin1String("apply-turn")) {
        return;
    }

    QString indexStr = link.path();
    if (indexStr.startsWith(QLatin1Char('/'))) {
        indexStr.remove(0, 1);
    }

    bool ok = false;
    const int turnIndex = indexStr.toInt(&ok);
    if (!ok || turnIndex < 0 || turnIndex >= m_history.size()) {
        return;
    }

    const ConversationEntry &entry = m_history.at(turnIndex);
    QList<QUrl> urls;
    urls.reserve(entry.matches.size());
    for (const AiSearchMatch &match : entry.matches) {
        if (match.url.isValid()) {
            urls.append(match.url);
        } else if (!match.path.isEmpty()) {
            urls.append(QUrl::fromLocalFile(match.path));
        }
    }

    qCInfo(DolphinAiDebug) << "Applying" << urls.size() << "AI search results to Dolphin view for" << entry.baseUrl.toLocalFile();
    Q_EMIT searchResultsReady(entry.baseUrl, entry.summary, urls);
}

void AiPanel::onRunnerStarted()
{
    if (m_progressWidget->isVisible()) {
        m_progressLabel->setText(i18nc("@info:progress", "Running %1…", m_activeAgentName));
    }
    updateUiState();
}

void AiPanel::onRunnerProgressUpdated(const QString &statusText)
{
    if (!statusText.isEmpty()) {
        m_progressLabel->setText(statusText);
    }
}

void AiPanel::onRunnerFinished(const AiSearchResult &result)
{
    stopProgressIndicator();

    ConversationEntry entry;
    entry.prompt = m_activePrompt;
    entry.agentName = m_activeAgentName;
    entry.baseUrl = m_activeBaseUrl;
    entry.summary = result.summary;
    entry.matches = result.matches;
    m_history.append(entry);

    renderConversationHistory();
    updateUiState();

    QList<QUrl> urls;
    urls.reserve(result.matches.size());
    for (const AiSearchMatch &match : result.matches) {
        if (match.url.isValid()) {
            urls.append(match.url);
        } else if (!match.path.isEmpty()) {
            urls.append(QUrl::fromLocalFile(match.path));
        }
    }

    Q_EMIT searchResultsReady(m_activeBaseUrl, result.summary, urls);
}

void AiPanel::onRunnerFailed(const QString &errorMessage, const QString &details)
{
    stopProgressIndicator();

    ConversationEntry entry;
    entry.prompt = m_activePrompt;
    entry.agentName = m_activeAgentName;
    entry.baseUrl = m_activeBaseUrl;
    entry.errorMessage = errorMessage;
    entry.errorDetails = details;
    entry.isError = true;
    m_history.append(entry);

    renderConversationHistory();
    updateUiState();
}

void AiPanel::onRunnerCancelled()
{
    stopProgressIndicator();

    ConversationEntry entry;
    entry.prompt = m_activePrompt;
    entry.agentName = m_activeAgentName;
    entry.baseUrl = m_activeBaseUrl;
    entry.isCancelled = true;
    m_history.append(entry);

    renderConversationHistory();
    updateUiState();
}

void AiPanel::onElapsedTimerTick()
{
    if (m_elapsedClock.isValid()) {
        m_elapsedLabel->setText(formatElapsedSeconds(m_elapsedClock.elapsed() / 1000));
    }
}

#include "moc_aipanel.cpp"
