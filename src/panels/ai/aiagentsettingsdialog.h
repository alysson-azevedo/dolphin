/*
 * SPDX-FileCopyrightText: 2026 Dolphin Contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef AIAGENTSETTINGSDIALOG_H
#define AIAGENTSETTINGSDIALOG_H

#include <QDialog>
#include <QString>

class AiAgentRegistry;
class QDialogButtonBox;
class QLineEdit;
class QPushButton;
class QSpinBox;
class QTreeWidget;

/**
 * @brief Lightweight dialog for inspecting detected AI CLI agents and
 *        configuring custom CLI agent settings and execution timeout.
 */
class AiAgentSettingsDialog : public QDialog
{
    Q_OBJECT

public:
    explicit AiAgentSettingsDialog(AiAgentRegistry *registry, QWidget *parent = nullptr);
    ~AiAgentSettingsDialog() override;

    QString customAgentCommand() const;
    void setCustomAgentCommand(const QString &command);

    QString customAgentArgs() const;
    void setCustomAgentArgs(const QString &args);

    int timeoutSeconds() const;
    void setTimeoutSeconds(int seconds);

public Q_SLOTS:
    void redetectAgents();
    void accept() override;

private:
    void setupUi();
    void loadFromSettings();
    void refreshDetectedAgentsList();

    AiAgentRegistry *m_registry = nullptr;

    QTreeWidget *m_agentsTree = nullptr;
    QPushButton *m_redetectButton = nullptr;
    QLineEdit *m_customCommandEdit = nullptr;
    QLineEdit *m_customArgsEdit = nullptr;
    QSpinBox *m_timeoutSpinBox = nullptr;
    QDialogButtonBox *m_buttonBox = nullptr;
};

#endif // AIAGENTSETTINGSDIALOG_H
