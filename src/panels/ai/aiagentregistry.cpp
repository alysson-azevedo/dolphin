/*
 * SPDX-FileCopyrightText: 2026 Dolphin Contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "aiagentregistry.h"

AiAgentRegistry::AiAgentRegistry(AiAgentAdapter::ExecutableResolver resolver)
{
    m_adapters.push_back(std::make_unique<AgyAgentAdapter>(resolver));
    m_adapters.push_back(std::make_unique<ClaudeAgentAdapter>(resolver));
    m_adapters.push_back(std::make_unique<CodexAgentAdapter>(resolver));
    m_adapters.push_back(std::make_unique<GeminiAgentAdapter>(resolver));
    m_adapters.push_back(std::make_unique<OpenCodeAgentAdapter>(resolver));

    auto custom = std::make_unique<CustomCliAgentAdapter>(resolver);
    m_customAdapter = custom.get();
    m_adapters.push_back(std::move(custom));

    redetect();
}

AiAgentRegistry::~AiAgentRegistry() = default;

void AiAgentRegistry::redetect()
{
    for (const auto &adapter : m_adapters) {
        adapter->redetect();
    }
}

QList<AiAgentAdapter *> AiAgentRegistry::allAdapters() const
{
    QList<AiAgentAdapter *> result;
    result.reserve(static_cast<qsizetype>(m_adapters.size()));
    for (const auto &adapter : m_adapters) {
        result.append(adapter.get());
    }
    return result;
}

QList<AiAgentAdapter *> AiAgentRegistry::availableAdapters() const
{
    QList<AiAgentAdapter *> result;
    for (const auto &adapter : m_adapters) {
        if (adapter->isAvailable()) {
            result.append(adapter.get());
        }
    }
    return result;
}

AiAgentAdapter *AiAgentRegistry::adapterById(const QString &id) const
{
    for (const auto &adapter : m_adapters) {
        if (adapter->id() == id) {
            return adapter.get();
        }
    }
    return nullptr;
}

AiAgentAdapter *AiAgentRegistry::defaultAdapter() const
{
    for (const auto &adapter : m_adapters) {
        if (adapter->isAvailable()) {
            return adapter.get();
        }
    }
    return nullptr;
}

void AiAgentRegistry::setCustomCliConfig(const QString &command, const QString &argsTemplate)
{
    if (!m_customAdapter) {
        return;
    }
    m_customAdapter->setCommand(command);
    m_customAdapter->setArgsTemplate(argsTemplate);
}

CustomCliAgentAdapter *AiAgentRegistry::customAdapter() const
{
    return m_customAdapter;
}
