/*
 * SPDX-FileCopyrightText: 2026 Dolphin Contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef AIAGENTREGISTRY_H
#define AIAGENTREGISTRY_H

#include "aiagentadapter.h"

#include <QList>
#include <QString>

#include <memory>
#include <vector>

/**
 * @brief Registry that manages built-in and custom CLI AI agent adapters.
 *
 * Automatically detects available CLI executables in $PATH (or via an injected
 * ExecutableResolver for testing) and selects a sensible default adapter.
 */
class AiAgentRegistry
{
public:
    explicit AiAgentRegistry(AiAgentAdapter::ExecutableResolver resolver = {});
    ~AiAgentRegistry();

    void redetect();

    QList<AiAgentAdapter *> allAdapters() const;
    QList<AiAgentAdapter *> availableAdapters() const;
    AiAgentAdapter *adapterById(const QString &id) const;
    AiAgentAdapter *defaultAdapter() const;

    void setCustomCliConfig(const QString &command, const QString &argsTemplate);
    CustomCliAgentAdapter *customAdapter() const;

private:
    std::vector<std::unique_ptr<AiAgentAdapter>> m_adapters;
    CustomCliAgentAdapter *m_customAdapter = nullptr;
};

#endif // AIAGENTREGISTRY_H
