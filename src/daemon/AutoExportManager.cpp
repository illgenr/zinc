#include "daemon/AutoExportManager.hpp"

#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSaveFile>
#include <QSet>

#ifdef Q_OS_UNIX
#include <sys/stat.h>
#endif

#include "ui/DataStore.hpp"

namespace zinc::daemon {
namespace {

bool writeJsonFileAtomic(const QString& filePath, const QByteArray& bytes, QString* error) {
    QSaveFile file(filePath);
    if (!file.open(QIODevice::WriteOnly)) {
        if (error) *error = file.errorString();
        return false;
    }
    if (file.write(bytes) != bytes.size()) {
        if (error) *error = file.errorString();
        return false;
    }
    if (!file.commit()) {
        if (error) *error = file.errorString();
        return false;
    }
    return true;
}

QString canonicalDirPath(const QString& path) {
    const QFileInfo info(path);
    const QString canon = info.canonicalFilePath();
    return canon.isEmpty() ? QDir::cleanPath(info.absoluteFilePath()) : canon;
}

bool removeManagedFileSafely(const QString& rootDir,
                             const QString& relPath,
                             bool* removedOut,
                             QString* errorOut) {
    if (removedOut) *removedOut = false;
    if (!isSafeRelativeManagedPath(relPath)) {
        if (errorOut) *errorOut = QStringLiteral("Refusing to prune unsafe relative path: %1").arg(relPath);
        return false;
    }

    const QString fullPath = QDir(rootDir).filePath(relPath);
    const QFileInfo info(fullPath);
    if (!info.exists() && !info.isSymLink()) {
        return true;
    }

    const QString expectedParent = relPath.startsWith(QLatin1String("attachments/"))
        ? QDir(rootDir).filePath(QStringLiteral("attachments"))
        : rootDir;
    const QFileInfo parentInfo(info.path());
    if (parentInfo.exists() && canonicalDirPath(info.path()) != canonicalDirPath(expectedParent)) {
        if (errorOut) {
            *errorOut = QStringLiteral("Refusing to prune file outside export directory: %1").arg(relPath);
        }
        return false;
    }

    if (!QFile::remove(fullPath)) {
        const QFileInfo after(fullPath);
        if (after.exists() || after.isSymLink()) {
            if (errorOut) {
                *errorOut = QStringLiteral("Failed to remove stale exported file: %1").arg(fullPath);
            }
            return false;
        }
    }

    if (removedOut) *removedOut = true;
    return true;
}

} // namespace

AutoExportManager::AutoExportManager(zinc::ui::DataStore* store,
                                     QString canonicalWorkspace,
                                     QString stateDir,
                                     QString runtimeDir,
                                     QList<AutoExportRule> configRules,
                                     QObject* parent)
    : QObject(parent)
    , store_(store)
    , canonicalWorkspace_(std::move(canonicalWorkspace))
    , stateDir_(std::move(stateDir))
    , runtimeDir_(std::move(runtimeDir))
    , configRules_(std::move(configRules))
{
}

AutoExportManager::~AutoExportManager() {
    shutdown(false);
}

QString AutoExportManager::dynamicRulesFilePath() const {
    return QDir(stateDir_).filePath(QStringLiteral("auto-exports.json"));
}

QString AutoExportManager::managedStateFilePath() const {
    return QDir(stateDir_).filePath(QStringLiteral("auto-export-state.json"));
}

bool AutoExportManager::ensureStateDir(QString* error) const {
    if (stateDir_.trimmed().isEmpty()) {
        if (error) *error = QStringLiteral("Daemon stateDir is not configured");
        return false;
    }
    if (!QDir().mkpath(stateDir_)) {
        if (error) *error = QStringLiteral("Failed to create state directory: %1").arg(stateDir_);
        return false;
    }
#ifdef Q_OS_UNIX
    ::chmod(QFile::encodeName(stateDir_).constData(), 0700);
#endif
    return true;
}

AutoExportManager::RuleEntry& AutoExportManager::initRuleEntry(AutoExportRule rule) {
    const QString id = rule.id;
    RuleEntry entry;
    entry.rule = std::move(rule);
    entry.state = entry.rule.enabled ? QStringLiteral("idle") : QStringLiteral("disabled");

    if (loadedState_.contains(id)) {
        const auto persisted = loadedState_.value(id);
        entry.managedDirectory = persisted.directory;
        entry.managedFiles = persisted.files;
    }

    entry.debounceTimer = std::make_unique<QTimer>(this);
    entry.debounceTimer->setSingleShot(true);
    connect(entry.debounceTimer.get(), &QTimer::timeout, this, [this, id]() {
        executeRule(id);
    });

    auto [it, inserted] = entries_.insert_or_assign(id, std::move(entry));
    Q_UNUSED(inserted);
    return it->second;
}

void AutoExportManager::loadManagedState() {
    loadedState_.clear();
    const QString path = managedStateFilePath();
    QFile file(path);
    if (!file.exists()) {
        return;
    }
    if (!file.open(QIODevice::ReadOnly)) {
        qWarning() << "AutoExportManager: failed to read managed state:" << path << file.errorString();
        return;
    }
    QJsonParseError parseErr{};
    const auto doc = QJsonDocument::fromJson(file.readAll(), &parseErr);
    if (parseErr.error != QJsonParseError::NoError || !doc.isObject()) {
        qWarning() << "AutoExportManager: invalid managed state JSON:" << path << parseErr.errorString();
        return;
    }
    const QJsonObject root = doc.object();
    const QJsonObject rulesObj = root.value(QStringLiteral("rules")).toObject();
    for (auto it = rulesObj.begin(); it != rulesObj.end(); ++it) {
        const QJsonObject entryObj = it.value().toObject();
        PersistedRuleState st;
        st.directory = normalizeExportDirectory(entryObj.value(QStringLiteral("directory")).toString());
        const QJsonArray filesArr = entryObj.value(QStringLiteral("files")).toArray();
        for (const auto& val : filesArr) {
            const QString rel = val.toString();
            if (isSafeRelativeManagedPath(rel)) {
                st.files.append(rel);
            }
        }
        st.files.sort();
        loadedState_.insert(it.key(), std::move(st));
    }
}

void AutoExportManager::loadDynamicRules() {
    const QString path = dynamicRulesFilePath();
    QFile file(path);
    if (!file.exists()) {
        return;
    }
    if (!file.open(QIODevice::ReadOnly)) {
        qWarning() << "AutoExportManager: failed to read dynamic rules:" << path << file.errorString();
        return;
    }
    QJsonParseError parseErr{};
    const auto doc = QJsonDocument::fromJson(file.readAll(), &parseErr);
    if (parseErr.error != QJsonParseError::NoError || !doc.isObject()) {
        qWarning() << "AutoExportManager: invalid dynamic rules JSON:" << path << parseErr.errorString();
        return;
    }

    const QJsonArray arr = doc.object().value(QStringLiteral("rules")).toArray();
    for (const auto& val : arr) {
        if (!val.isObject()) {
            qWarning() << "AutoExportManager: skipping non-object dynamic rule entry";
            continue;
        }
        QString err;
        auto parsed = ruleFromJson(val.toObject(), AutoExportSource::Dynamic, &err);
        if (!parsed) {
            qWarning() << "AutoExportManager: skipping invalid dynamic rule:" << err;
            continue;
        }
        if (entries_.contains(parsed->id)) {
            qWarning() << "AutoExportManager: skipping dynamic rule colliding with existing id:" << parsed->id;
            continue;
        }
        if (!validateAutoExportDirectorySafety(
                parsed->directory, canonicalWorkspace_, stateDir_, runtimeDir_, &err)) {
            qWarning() << "AutoExportManager: skipping unsafe dynamic rule" << parsed->id << ":" << err;
            continue;
        }
        bool dirConflict = false;
        for (auto it = entries_.cbegin(); it != entries_.cend(); ++it) {
            if (it->second.rule.directory == parsed->directory) {
                qWarning() << "AutoExportManager: skipping dynamic rule" << parsed->id
                           << "due to directory conflict with" << it->first;
                dirConflict = true;
                break;
            }
        }
        if (dirConflict) {
            continue;
        }
        initRuleEntry(std::move(*parsed));
    }
}

bool AutoExportManager::saveDynamicRules(QString* error) const {
    if (!ensureStateDir(error)) {
        return false;
    }
    QJsonArray arr;
    for (auto it = entries_.cbegin(); it != entries_.cend(); ++it) {
        if (it->second.rule.source == AutoExportSource::Dynamic) {
            arr.append(ruleToJson(it->second.rule));
        }
    }
    const QJsonObject root{
        {QStringLiteral("version"), 1},
        {QStringLiteral("rules"), arr},
    };
    const QByteArray bytes = QJsonDocument(root).toJson(QJsonDocument::Indented);
    return writeJsonFileAtomic(dynamicRulesFilePath(), bytes, error);
}

bool AutoExportManager::saveManagedState(QString* error) const {
    if (!ensureStateDir(error)) {
        return false;
    }
    QJsonObject rulesObj;
    for (auto it = entries_.cbegin(); it != entries_.cend(); ++it) {
        if (it->second.managedDirectory.isEmpty() && it->second.managedFiles.isEmpty()) {
            continue;
        }
        QJsonArray filesArr;
        for (const QString& rel : it->second.managedFiles) {
            filesArr.append(rel);
        }
        rulesObj.insert(it->first, QJsonObject{
            {QStringLiteral("directory"), it->second.managedDirectory},
            {QStringLiteral("files"), filesArr},
        });
    }
    const QJsonObject root{
        {QStringLiteral("version"), 1},
        {QStringLiteral("rules"), rulesObj},
    };
    const QByteArray bytes = QJsonDocument(root).toJson(QJsonDocument::Indented);
    return writeJsonFileAtomic(managedStateFilePath(), bytes, error);
}

void AutoExportManager::connectStoreSignals() {
    if (!store_) {
        return;
    }
    connections_.append(connect(store_, &zinc::ui::DataStore::pageContentChanged, this,
        [this](const QString& pageId) {
            if (!store_) {
                return;
            }
            const auto page = store_->getPage(pageId);
            const QString notebookId = page.value(QStringLiteral("notebookId")).toString();
            if (!notebookId.isEmpty()) {
                scheduleMatchingNotebook(notebookId);
            } else {
                scheduleAllEnabled(false);
            }
        }));

    connections_.append(connect(store_, &zinc::ui::DataStore::pagesChanged, this,
        [this]() {
            scheduleAllEnabled(false);
        }));

    connections_.append(connect(store_, &zinc::ui::DataStore::notebooksChanged, this,
        [this]() {
            scheduleAllEnabled(false);
        }));

    connections_.append(connect(store_, &zinc::ui::DataStore::attachmentsChanged, this,
        [this]() {
            scheduleAllEnabled(true);
        }));
}

void AutoExportManager::disconnectStoreSignals() {
    for (const auto& conn : connections_) {
        disconnect(conn);
    }
    connections_.clear();
}

void AutoExportManager::start() {
    if (started_) {
        return;
    }
    started_ = true;

    loadManagedState();

    for (auto rule : configRules_) {
        rule.source = AutoExportSource::Config;
        rule.directory = normalizeExportDirectory(rule.directory);
        rule.format = normalizeExportFormat(rule.format);
        if (!entries_.contains(rule.id)) {
            initRuleEntry(std::move(rule));
        }
    }

    loadDynamicRules();
    connectStoreSignals();

    QStringList ruleIds;
    ruleIds.reserve(static_cast<qsizetype>(entries_.size()));
    for (const auto& [id, entry] : entries_) {
        Q_UNUSED(entry);
        ruleIds.append(id);
    }
    for (const QString& id : ruleIds) {
        const auto it = entries_.find(id);
        if (it != entries_.end() && it->second.rule.enabled && it->second.rule.exportOnStart) {
            executeRule(id);
        }
    }
}

void AutoExportManager::shutdown(bool flushPending) {
    disconnectStoreSignals();

    QStringList pendingIds;
    for (auto it = entries_.begin(); it != entries_.end(); ++it) {
        if (it->second.debounceTimer) {
            it->second.debounceTimer->stop();
        }
        if (it->second.pending) {
            pendingIds.append(it->first);
        }
    }

    if (flushPending && store_ && store_->isReady()) {
        for (const QString& id : pendingIds) {
            executeRule(id);
        }
    }

    started_ = false;
}

void AutoExportManager::scheduleRule(RuleEntry& entry) {
    if (!entry.rule.enabled) {
        return;
    }
    entry.pending = true;
    if (entry.debounceTimer) {
        entry.debounceTimer->start(entry.rule.debounceMs);
    }
}

void AutoExportManager::scheduleMatchingNotebook(const QString& notebookId) {
    for (auto it = entries_.begin(); it != entries_.end(); ++it) {
        if (!it->second.rule.enabled) {
            continue;
        }
        if (it->second.resolvedNotebookId.isEmpty() || it->second.resolvedNotebookId == notebookId) {
            scheduleRule(it->second);
        }
    }
}

void AutoExportManager::scheduleAllEnabled(bool attachmentsOnly) {
    for (auto it = entries_.begin(); it != entries_.end(); ++it) {
        if (!it->second.rule.enabled) {
            continue;
        }
        if (attachmentsOnly && !it->second.rule.includeAttachments) {
            continue;
        }
        scheduleRule(it->second);
    }
}

NotebookResolveState resolveNotebookSelector(zinc::ui::DataStore* store,
                                             const QString& selector,
                                             QString* notebookIdOut,
                                             QString* errorOut) {
    if (!store || !store->isReady()) {
        if (errorOut) *errorOut = QStringLiteral("Workspace database is not ready");
        return NotebookResolveState::NotReady;
    }

    const QString trimmed = selector.trimmed();
    if (!trimmed.isEmpty() && !store->getNotebook(trimmed).isEmpty()) {
        if (notebookIdOut) *notebookIdOut = trimmed;
        return NotebookResolveState::Found;
    }

    QStringList matchedIds;
    const auto notebooks = store->getAllNotebooks();
    for (const auto& item : notebooks) {
        const auto map = item.toMap();
        if (map.value(QStringLiteral("name")).toString() == trimmed) {
            const QString id = map.value(QStringLiteral("notebookId")).toString();
            if (!id.isEmpty()) {
                matchedIds.append(id);
            }
        }
    }

    if (matchedIds.isEmpty()) {
        if (errorOut) *errorOut = QStringLiteral("Notebook '%1' not found").arg(trimmed);
        return NotebookResolveState::NotFound;
    }
    if (matchedIds.size() > 1) {
        if (errorOut) {
            *errorOut = QStringLiteral("Ambiguous notebook name '%1'; specify its notebookId instead").arg(trimmed);
        }
        return NotebookResolveState::Ambiguous;
    }

    if (notebookIdOut) *notebookIdOut = matchedIds.first();
    return NotebookResolveState::Found;
}

bool AutoExportManager::resolveNotebook(const QString& selector,
                                        QString* notebookIdOut,
                                        QString* stateOut,
                                        QString* errorOut) const {
    const auto state = resolveNotebookSelector(store_, selector, notebookIdOut, errorOut);
    if (stateOut && state != NotebookResolveState::Found) {
        *stateOut = state == NotebookResolveState::NotFound ? QStringLiteral("waiting")
                                                             : QStringLiteral("error");
    }
    return state == NotebookResolveState::Found;
}

AutoExportManager::RunResult AutoExportManager::executeRule(const QString& id) {
    RunResult result;
    auto it = entries_.find(id);
    if (it == entries_.end()) {
        result.found = false;
        result.error = QStringLiteral("Export rule '%1' not found").arg(id);
        return result;
    }
    result.found = true;

    RuleEntry& entry = it->second;
    if (entry.debounceTimer) {
        entry.debounceTimer->stop();
    }
    entry.pending = false;

    QString notebookId;
    QString resolveState;
    QString resolveErr;
    if (!resolveNotebook(entry.rule.notebook, &notebookId, &resolveState, &resolveErr)) {
        entry.resolvedNotebookId.clear();
        entry.state = resolveState;
        entry.lastError = resolveErr;
        if (resolveState == QLatin1String("error")) {
            qWarning() << "AutoExportManager:" << id << resolveErr;
        }
        result.ok = false;
        result.error = resolveErr;
        result.json = entryToJson(entry);
        return result;
    }

    entry.resolvedNotebookId = notebookId;
    const auto exportRes = store_->exportNotebookDirect(
        notebookId, entry.rule.directory, entry.rule.format, entry.rule.includeAttachments);
    if (!exportRes.ok) {
        entry.state = QStringLiteral("error");
        entry.lastError = exportRes.error;
        qWarning() << "AutoExportManager:" << id << exportRes.error;
        result.ok = false;
        result.error = exportRes.error;
        result.json = entryToJson(entry);
        return result;
    }

    const QStringList previousFiles = (entry.managedDirectory == entry.rule.directory)
        ? entry.managedFiles
        : QStringList{};
    const QStringList staleFiles = computeStaleManagedFiles(previousFiles, exportRes.managedFiles);

    QSet<QString> nextManagedSet;
    for (const QString& rel : exportRes.managedFiles) {
        nextManagedSet.insert(rel);
    }

    int removedCount = 0;
    bool prunedAttachment = false;
    QString pruneError;
    for (const QString& rel : staleFiles) {
        bool removed = false;
        QString rmErr;
        if (!removeManagedFileSafely(entry.rule.directory, rel, &removed, &rmErr)) {
            if (pruneError.isEmpty()) {
                pruneError = rmErr;
            }
            nextManagedSet.insert(rel);
        } else if (removed) {
            ++removedCount;
            if (rel.startsWith(QLatin1String("attachments/"))) {
                prunedAttachment = true;
            }
        }
    }

    if (prunedAttachment) {
        QDir(entry.rule.directory).rmdir(QStringLiteral("attachments"));
    }

    QStringList nextManaged = nextManagedSet.values();
    nextManaged.sort();
    entry.managedDirectory = entry.rule.directory;
    entry.managedFiles = nextManaged;

    QString stateSaveErr;
    if (!saveManagedState(&stateSaveErr)) {
        qWarning() << "AutoExportManager: failed to persist managed state:" << stateSaveErr;
    }

    entry.lastExportAt = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
    ++entry.exportCount;
    entry.pageCount = exportRes.pageCount;
    entry.attachmentCount = exportRes.attachmentCount;
    entry.lastFilesWritten = exportRes.filesWritten;
    entry.lastFilesUnchanged = exportRes.filesUnchanged;
    entry.lastFilesRemoved = removedCount;

    if (!pruneError.isEmpty()) {
        entry.state = QStringLiteral("error");
        entry.lastError = pruneError;
        qWarning() << "AutoExportManager:" << id << pruneError;
        result.ok = false;
        result.error = pruneError;
    } else {
        entry.state = entry.rule.enabled ? QStringLiteral("ok") : QStringLiteral("disabled");
        entry.lastError.clear();
        result.ok = true;
    }

    result.json = entryToJson(entry);
    return result;
}

AutoExportManager::AddRuleResult AutoExportManager::addDynamicRule(AutoExportRule rule) {
    AddRuleResult res;
    rule.id = rule.id.trimmed();
    rule.notebook = rule.notebook.trimmed();
    rule.directory = normalizeExportDirectory(rule.directory);
    rule.format = normalizeExportFormat(rule.format);
    rule.source = AutoExportSource::Dynamic;

    QString err;
    if (!validateAutoExportRule(rule, &err)) {
        res.errorCode = QStringLiteral("invalid-arguments");
        res.errorMessage = err;
        return res;
    }
    if (!validateAutoExportDirectorySafety(
            rule.directory, canonicalWorkspace_, stateDir_, runtimeDir_, &err)) {
        res.errorCode = QStringLiteral("unsafe-directory");
        res.errorMessage = err;
        return res;
    }
    if (entries_.contains(rule.id)) {
        res.errorCode = QStringLiteral("rule-exists");
        res.errorMessage = QStringLiteral("Export rule '%1' already exists").arg(rule.id);
        return res;
    }
    for (auto it = entries_.cbegin(); it != entries_.cend(); ++it) {
        if (it->second.rule.directory == rule.directory) {
            res.errorCode = QStringLiteral("directory-conflict");
            res.errorMessage = QStringLiteral("Export directory '%1' is already used by rule '%2'")
                                   .arg(rule.directory, it->first);
            return res;
        }
    }

    const QString id = rule.id;
    const bool runNow = rule.enabled && rule.exportOnStart;
    initRuleEntry(std::move(rule));

    if (!saveDynamicRules(&err)) {
        entries_.erase(id);
        res.errorCode = QStringLiteral("persist-failed");
        res.errorMessage = QStringLiteral("Failed to save dynamic export rules: %1").arg(err);
        return res;
    }

    if (runNow) {
        executeRule(id);
    }

    res.ok = true;
    res.ruleJson = entryToJson(entries_.at(id));
    return res;
}

AutoExportManager::RemoveRuleResult AutoExportManager::removeDynamicRule(const QString& id) {
    RemoveRuleResult res;
    auto it = entries_.find(id);
    if (it == entries_.end()) {
        res.errorCode = QStringLiteral("not-found");
        res.errorMessage = QStringLiteral("Export rule '%1' not found").arg(id);
        return res;
    }
    if (it->second.rule.source == AutoExportSource::Config) {
        res.errorCode = QStringLiteral("config-rule");
        res.errorMessage = QStringLiteral("Export rule '%1' is defined in config and cannot be removed dynamically")
                               .arg(id);
        return res;
    }

    if (it->second.debounceTimer) {
        it->second.debounceTimer->stop();
    }
    entries_.erase(it);

    QString err;
    if (!saveDynamicRules(&err)) {
        res.errorCode = QStringLiteral("persist-failed");
        res.errorMessage = QStringLiteral("Failed to save dynamic export rules: %1").arg(err);
        return res;
    }
    if (!saveManagedState(&err)) {
        qWarning() << "AutoExportManager: failed to persist managed state after remove:" << err;
    }

    res.ok = true;
    return res;
}

AutoExportManager::RunResult AutoExportManager::runRuleNow(const QString& id) {
    return executeRule(id);
}

AutoExportManager::RunAllResult AutoExportManager::runAllEnabledNow() {
    RunAllResult all;
    QStringList failedMessages;
    QStringList ruleIds;
    ruleIds.reserve(static_cast<qsizetype>(entries_.size()));
    for (const auto& [id, entry] : entries_) {
        Q_UNUSED(entry);
        ruleIds.append(id);
    }
    for (const QString& id : ruleIds) {
        const auto it = entries_.find(id);
        if (it == entries_.end() || !it->second.rule.enabled) {
            continue;
        }
        const auto runRes = executeRule(id);
        all.results.append(runRes.json);
        if (!runRes.ok) {
            all.ok = false;
            failedMessages.append(QStringLiteral("%1: %2").arg(id, runRes.error));
        }
    }
    if (!failedMessages.isEmpty()) {
        all.summaryError = failedMessages.join(QStringLiteral("; "));
    }
    return all;
}

QJsonObject AutoExportManager::entryToJson(const RuleEntry& entry) const {
    QJsonObject obj = ruleToJson(entry.rule);
    obj.insert(QStringLiteral("resolvedNotebookId"), entry.resolvedNotebookId);
    obj.insert(QStringLiteral("state"), entry.state);
    obj.insert(QStringLiteral("lastExportAt"), entry.lastExportAt);
    obj.insert(QStringLiteral("lastError"), entry.lastError);
    obj.insert(QStringLiteral("exportCount"), entry.exportCount);
    obj.insert(QStringLiteral("pageCount"), entry.pageCount);
    obj.insert(QStringLiteral("attachmentCount"), entry.attachmentCount);
    obj.insert(QStringLiteral("lastFilesWritten"), entry.lastFilesWritten);
    obj.insert(QStringLiteral("lastFilesUnchanged"), entry.lastFilesUnchanged);
    obj.insert(QStringLiteral("lastFilesRemoved"), entry.lastFilesRemoved);
    obj.insert(QStringLiteral("managedFileCount"), entry.managedFiles.size());
    obj.insert(QStringLiteral("pending"), entry.pending);
    return obj;
}

QJsonArray AutoExportManager::listRulesJson() const {
    QJsonArray arr;
    for (auto it = entries_.cbegin(); it != entries_.cend(); ++it) {
        arr.append(entryToJson(it->second));
    }
    return arr;
}

QJsonObject AutoExportManager::summaryJson() const {
    int enabledCount = 0;
    int failingCount = 0;
    for (auto it = entries_.cbegin(); it != entries_.cend(); ++it) {
        if (it->second.rule.enabled) {
            ++enabledCount;
            if (it->second.state == QLatin1String("error")) {
                ++failingCount;
            }
        }
    }
    return QJsonObject{
        {QStringLiteral("ruleCount"), static_cast<int>(entries_.size())},
        {QStringLiteral("enabledCount"), enabledCount},
        {QStringLiteral("failingCount"), failingCount},
    };
}

} // namespace zinc::daemon
