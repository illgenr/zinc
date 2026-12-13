#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QMap>
#include <QMetaObject>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>

#include <map>
#include <memory>

#include "daemon/AutoExportRule.hpp"

namespace zinc::ui {
class DataStore;
}

namespace zinc::daemon {

enum class NotebookResolveState { Found, NotFound, Ambiguous, NotReady };

// Resolves a notebook selector: an exact notebook id first, then a unique exact name.
[[nodiscard]] NotebookResolveState resolveNotebookSelector(zinc::ui::DataStore* store,
                                                           const QString& selector,
                                                           QString* notebookIdOut,
                                                           QString* errorOut = nullptr);

/**
 * AutoExportManager - Watches DataStore changes and exports configured notebooks
 * directly into target directories with debouncing and stale-file pruning.
 */
class AutoExportManager : public QObject {
    Q_OBJECT

public:
    struct AddRuleResult {
        bool ok = false;
        QString errorCode;
        QString errorMessage;
        QJsonObject ruleJson;
    };

    struct RemoveRuleResult {
        bool ok = false;
        QString errorCode;
        QString errorMessage;
    };

    struct RunResult {
        bool ok = false;
        bool found = false;
        QString error;
        QJsonObject json;
    };

    struct RunAllResult {
        bool ok = true;
        QString summaryError;
        QJsonArray results;
    };

    AutoExportManager(zinc::ui::DataStore* store,
                      QString canonicalWorkspace,
                      QString stateDir,
                      QString runtimeDir,
                      QList<AutoExportRule> configRules,
                      QObject* parent = nullptr);
    ~AutoExportManager() override;

    AutoExportManager(const AutoExportManager&) = delete;
    AutoExportManager& operator=(const AutoExportManager&) = delete;

    void start();
    void shutdown(bool flushPending = true);

    [[nodiscard]] AddRuleResult addDynamicRule(AutoExportRule rule);
    [[nodiscard]] RemoveRuleResult removeDynamicRule(const QString& id);
    [[nodiscard]] RunResult runRuleNow(const QString& id);
    [[nodiscard]] RunAllResult runAllEnabledNow();

    [[nodiscard]] QJsonArray listRulesJson() const;
    [[nodiscard]] QJsonObject summaryJson() const;

private:
    struct PersistedRuleState {
        QString directory;
        QStringList files;
    };

    struct RuleEntry {
        AutoExportRule rule;
        QString resolvedNotebookId;
        QString state = QStringLiteral("idle"); // disabled | idle | waiting | ok | error
        QString lastExportAt;
        QString lastError;
        int exportCount = 0;
        int pageCount = 0;
        int attachmentCount = 0;
        int lastFilesWritten = 0;
        int lastFilesUnchanged = 0;
        int lastFilesRemoved = 0;
        bool pending = false;
        QString managedDirectory;
        QStringList managedFiles;
        std::unique_ptr<QTimer> debounceTimer;
    };

    void connectStoreSignals();
    void disconnectStoreSignals();
    void loadDynamicRules();
    void loadManagedState();
    bool saveDynamicRules(QString* error = nullptr) const;
    bool saveManagedState(QString* error = nullptr) const;
    bool ensureStateDir(QString* error = nullptr) const;
    [[nodiscard]] QString dynamicRulesFilePath() const;
    [[nodiscard]] QString managedStateFilePath() const;

    RuleEntry& initRuleEntry(AutoExportRule rule);
    void scheduleRule(RuleEntry& entry);
    void scheduleMatchingNotebook(const QString& notebookId);
    void scheduleAllEnabled(bool attachmentsOnly);
    bool resolveNotebook(const QString& selector,
                         QString* notebookIdOut,
                         QString* stateOut,
                         QString* errorOut) const;
    RunResult executeRule(const QString& id);
    [[nodiscard]] QJsonObject entryToJson(const RuleEntry& entry) const;

    zinc::ui::DataStore* store_ = nullptr;
    QString canonicalWorkspace_;
    QString stateDir_;
    QString runtimeDir_;
    QList<AutoExportRule> configRules_;
    std::map<QString, RuleEntry> entries_;
    QMap<QString, PersistedRuleState> loadedState_;
    QList<QMetaObject::Connection> connections_;
    bool started_ = false;
};

} // namespace zinc::daemon
