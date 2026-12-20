/*
 * SPDX-FileCopyrightText: 2026 Dolphin Contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "aiagentsettingsdialog.h"

#include "aiagentadapter.h"
#include "aiagentregistry.h"
#include "dolphin_aipanelsettings.h"

#include <KColorScheme>
#include <KLocalizedString>

#include <QAbstractItemView>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QVBoxLayout>

AiAgentSettingsDialog::AiAgentSettingsDialog(AiAgentRegistry *registry, QWidget *parent)
    : QDialog(parent)
    , m_registry(registry)
{
    setWindowTitle(i18nc("@title:window", "Configure AI Agents"));
    setMinimumWidth(480);

    setupUi();
    loadFromSettings();
    refreshDetectedAgentsList();
}

AiAgentSettingsDialog::~AiAgentSettingsDialog() = default;

QString AiAgentSettingsDialog::customAgentCommand() const
{
    return m_customCommandEdit ? m_customCommandEdit->text().trimmed() : QString();
}

void AiAgentSettingsDialog::setCustomAgentCommand(const QString &command)
{
    if (m_customCommandEdit) {
        m_customCommandEdit->setText(command);
    }
}

QString AiAgentSettingsDialog::customAgentArgs() const
{
    return m_customArgsEdit ? m_customArgsEdit->text().trimmed() : QString();
}

void AiAgentSettingsDialog::setCustomAgentArgs(const QString &args)
{
    if (m_customArgsEdit) {
        m_customArgsEdit->setText(args);
    }
}

int AiAgentSettingsDialog::timeoutSeconds() const
{
    return m_timeoutSpinBox ? m_timeoutSpinBox->value() : 0;
}

void AiAgentSettingsDialog::setTimeoutSeconds(int seconds)
{
    if (m_timeoutSpinBox) {
        m_timeoutSpinBox->setValue(qMax(0, seconds));
    }
}

void AiAgentSettingsDialog::redetectAgents()
{
    if (m_registry) {
        m_registry->redetect();
    }
    refreshDetectedAgentsList();
}

void AiAgentSettingsDialog::accept()
{
    AiPanelSettings::setCustomAgentCommand(customAgentCommand());
    AiPanelSettings::setCustomAgentArgs(customAgentArgs());
    AiPanelSettings::setTimeoutSeconds(timeoutSeconds());
    AiPanelSettings::self()->save();

    QDialog::accept();
}

void AiAgentSettingsDialog::setupUi()
{
    auto *mainLayout = new QVBoxLayout(this);
    mainLayout->setSpacing(10);

    // 1. Detected CLI agents section
    auto *agentsGroup = new QGroupBox(i18nc("@title:group", "Detected CLI Agents"), this);
    auto *agentsLayout = new QVBoxLayout(agentsGroup);

    m_agentsTree = new QTreeWidget(agentsGroup);
    m_agentsTree->setObjectName(QStringLiteral("detectedAgentsTree"));
    m_agentsTree->setColumnCount(2);
    m_agentsTree->setHeaderLabels({
        i18nc("@title:column", "Agent"),
        i18nc("@title:column", "Executable"),
    });
    m_agentsTree->setRootIsDecorated(false);
    m_agentsTree->setAlternatingRowColors(true);
    m_agentsTree->setSelectionMode(QAbstractItemView::NoSelection);
    m_agentsTree->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_agentsTree->header()->setStretchLastSection(true);
    m_agentsTree->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_agentsTree->setMinimumHeight(140);
    agentsLayout->addWidget(m_agentsTree);

    auto *redetectLayout = new QHBoxLayout();
    redetectLayout->addStretch(1);
    m_redetectButton = new QPushButton(QIcon::fromTheme(QStringLiteral("view-refresh")), i18nc("@action:button", "Redetect"), agentsGroup);
    m_redetectButton->setObjectName(QStringLiteral("redetectButton"));
    m_redetectButton->setToolTip(i18nc("@info:tooltip", "Scan PATH again for available AI CLI agents"));
    connect(m_redetectButton, &QPushButton::clicked, this, &AiAgentSettingsDialog::redetectAgents);
    redetectLayout->addWidget(m_redetectButton);
    agentsLayout->addLayout(redetectLayout);

    mainLayout->addWidget(agentsGroup);

    // 2. Custom CLI agent section
    auto *customGroup = new QGroupBox(i18nc("@title:group", "Custom CLI Agent"), this);
    auto *customForm = new QFormLayout(customGroup);

    m_customCommandEdit = new QLineEdit(customGroup);
    m_customCommandEdit->setObjectName(QStringLiteral("customCommandEdit"));
    m_customCommandEdit->setPlaceholderText(i18nc("@info:placeholder", "e.g., /usr/local/bin/my-agent or my-agent"));
    m_customCommandEdit->setClearButtonEnabled(true);
    customForm->addRow(i18nc("@label:textbox", "Command:"), m_customCommandEdit);

    m_customArgsEdit = new QLineEdit(customGroup);
    m_customArgsEdit->setObjectName(QStringLiteral("customArgsEdit"));
    m_customArgsEdit->setPlaceholderText(i18nc("@info:placeholder", "e.g., --dir {cwd} --prompt {prompt}"));
    m_customArgsEdit->setClearButtonEnabled(true);
    customForm->addRow(i18nc("@label:textbox", "Arguments:"), m_customArgsEdit);

    auto *placeholderHelp = new QLabel(i18nc("@info",
                                             "Supported placeholders: <b>{prompt}</b> (the full search prompt) and <b>{cwd}</b> (the current folder path). "
                                             "If <b>{prompt}</b> is omitted, the prompt is sent via standard input."),
                                       customGroup);
    placeholderHelp->setObjectName(QStringLiteral("placeholderHelpLabel"));
    placeholderHelp->setWordWrap(true);
    QFont helpFont = placeholderHelp->font();
    helpFont.setPointSizeF(qMax(helpFont.pointSizeF() - 1.0, 8.0));
    placeholderHelp->setFont(helpFont);
    QPalette helpPalette = placeholderHelp->palette();
    helpPalette.setColor(QPalette::WindowText, KColorScheme(QPalette::Active, KColorScheme::Window).foreground(KColorScheme::InactiveText).color());
    placeholderHelp->setPalette(helpPalette);
    customForm->addRow(QString(), placeholderHelp);

    mainLayout->addWidget(customGroup);

    // 3. Execution timeout
    auto *executionGroup = new QGroupBox(i18nc("@title:group", "Execution"), this);
    auto *executionForm = new QFormLayout(executionGroup);

    m_timeoutSpinBox = new QSpinBox(executionGroup);
    m_timeoutSpinBox->setObjectName(QStringLiteral("timeoutSpinBox"));
    m_timeoutSpinBox->setRange(0, 3600);
    m_timeoutSpinBox->setSuffix(i18nc("@label:spinbox suffix for seconds", " s"));
    m_timeoutSpinBox->setSpecialValueText(i18nc("@label:spinbox value 0 disables timeout", "No timeout"));
    m_timeoutSpinBox->setToolTip(i18nc("@info:tooltip", "Maximum time to wait for an AI agent before cancelling (0 disables the timeout)"));
    executionForm->addRow(i18nc("@label:spinbox", "Timeout (seconds):"), m_timeoutSpinBox);

    mainLayout->addWidget(executionGroup);

    // 4. Dialog buttons
    m_buttonBox = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    m_buttonBox->setObjectName(QStringLiteral("buttonBox"));
    connect(m_buttonBox, &QDialogButtonBox::accepted, this, &AiAgentSettingsDialog::accept);
    connect(m_buttonBox, &QDialogButtonBox::rejected, this, &AiAgentSettingsDialog::reject);
    mainLayout->addWidget(m_buttonBox);
}

void AiAgentSettingsDialog::loadFromSettings()
{
    m_customCommandEdit->setText(AiPanelSettings::customAgentCommand());
    m_customArgsEdit->setText(AiPanelSettings::customAgentArgs());
    m_timeoutSpinBox->setValue(qMax(0, AiPanelSettings::timeoutSeconds()));
}

void AiAgentSettingsDialog::refreshDetectedAgentsList()
{
    if (!m_agentsTree) {
        return;
    }

    m_agentsTree->clear();
    if (!m_registry) {
        return;
    }

    const QColor mutedColor = KColorScheme(QPalette::Active, KColorScheme::View).foreground(KColorScheme::InactiveText).color();
    const QList<AiAgentAdapter *> adapters = m_registry->allAdapters();

    for (AiAgentAdapter *adapter : adapters) {
        auto *item = new QTreeWidgetItem(m_agentsTree);
        item->setText(0, adapter->displayName());
        item->setData(0, Qt::UserRole, adapter->id());

        const QString resolvedPath = adapter->resolvedExecutablePath();
        if (resolvedPath.isEmpty()) {
            item->setText(1, i18nc("@item:inlistbox", "Not found in PATH"));
            item->setForeground(1, mutedColor);
        } else {
            item->setText(1, resolvedPath);
        }
    }
}

#include "moc_aiagentsettingsdialog.cpp"
