#pragma once

#include <QObject>
#include <QString>
#include <QStringList>

namespace zinc::ui {

class DataStore;

class DeveloperConsoleController : public QObject {
    Q_OBJECT
    Q_MOC_INCLUDE("ui/DataStore.hpp")
    Q_PROPERTY(DataStore* dataStore READ dataStore WRITE setDataStore NOTIFY dataStoreChanged)
    Q_PROPERTY(QString consoleText READ consoleText NOTIFY consoleTextChanged)
    Q_PROPERTY(QString logText READ logText NOTIFY logTextChanged)
    Q_PROPERTY(bool readWholeLogFile READ readWholeLogFile WRITE setReadWholeLogFile NOTIFY readWholeLogFileChanged)
    Q_PROPERTY(int logTailLineCount READ logTailLineCount WRITE setLogTailLineCount NOTIFY logTailLineCountChanged)
    Q_PROPERTY(bool debugAttachments READ debugAttachments WRITE setDebugAttachments NOTIFY debugAttachmentsChanged)
    Q_PROPERTY(bool debugSync READ debugSync WRITE setDebugSync NOTIFY debugSyncChanged)
    Q_PROPERTY(bool debugUi READ debugUi WRITE setDebugUi NOTIFY debugUiChanged)
    Q_PROPERTY(bool debugSearchUi READ debugSearchUi WRITE setDebugSearchUi NOTIFY debugSearchUiChanged)
    Q_PROPERTY(bool debugSyncUi READ debugSyncUi WRITE setDebugSyncUi NOTIFY debugSyncUiChanged)
    Q_PROPERTY(bool debugWindowGeometry READ debugWindowGeometry WRITE setDebugWindowGeometry NOTIFY debugWindowGeometryChanged)
    Q_PROPERTY(bool debugKanban READ debugKanban WRITE setDebugKanban NOTIFY debugKanbanChanged)
    Q_PROPERTY(bool debugNetworkApi READ debugNetworkApi WRITE setDebugNetworkApi NOTIFY debugNetworkApiChanged)
    Q_PROPERTY(int debugFlagRevision READ debugFlagRevision NOTIFY debugFlagRevisionChanged)

public:
    explicit DeveloperConsoleController(QObject* parent = nullptr);

    [[nodiscard]] DataStore* dataStore() const;
    void setDataStore(DataStore* store);

    [[nodiscard]] QString consoleText() const;
    [[nodiscard]] QString logText() const;
    [[nodiscard]] bool readWholeLogFile() const;
    void setReadWholeLogFile(bool enabled);
    [[nodiscard]] int logTailLineCount() const;
    void setLogTailLineCount(int lineCount);
    [[nodiscard]] bool debugAttachments() const;
    void setDebugAttachments(bool enabled);
    [[nodiscard]] bool debugSync() const;
    void setDebugSync(bool enabled);
    [[nodiscard]] bool debugUi() const;
    void setDebugUi(bool enabled);
    [[nodiscard]] bool debugSearchUi() const;
    void setDebugSearchUi(bool enabled);
    [[nodiscard]] bool debugSyncUi() const;
    void setDebugSyncUi(bool enabled);
    [[nodiscard]] bool debugWindowGeometry() const;
    void setDebugWindowGeometry(bool enabled);
    [[nodiscard]] bool debugKanban() const;
    void setDebugKanban(bool enabled);
    [[nodiscard]] bool debugNetworkApi() const;
    void setDebugNetworkApi(bool enabled);
    [[nodiscard]] int debugFlagRevision() const;

    Q_INVOKABLE int runCommand(const QString& commandText);
    Q_INVOKABLE void clearConsole();
    Q_INVOKABLE void refreshLog();
    Q_INVOKABLE bool debugFlagEnabled(const QString& cliFlag) const;
    Q_INVOKABLE void setDebugFlagEnabled(const QString& cliFlag, bool enabled);
    Q_INVOKABLE void initializeDebugFlagsFromArguments(const QStringList& arguments);

signals:
    void dataStoreChanged();
    void consoleTextChanged();
    void logTextChanged();
    void readWholeLogFileChanged();
    void logTailLineCountChanged();
    void debugAttachmentsChanged();
    void debugSyncChanged();
    void debugUiChanged();
    void debugSearchUiChanged();
    void debugSyncUiChanged();
    void debugWindowGeometryChanged();
    void debugKanbanChanged();
    void debugNetworkApiChanged();
    void debugFlagRevisionChanged();

private:
    void setDebugFlag(const QString& cliFlag, bool enabled);
    void bumpDebugFlagRevision();
    void updateLogTextFromRaw();

    DataStore* dataStore_ = nullptr;
    QString consoleText_;
    QString logText_;
    QString rawLogText_;
    bool readWholeLogFile_ = false;
    int logTailLineCount_ = 500;
    bool debugAttachments_ = false;
    bool debugSync_ = false;
    bool debugUi_ = false;
    bool debugSearchUi_ = false;
    bool debugSyncUi_ = false;
    bool debugWindowGeometry_ = false;
    bool debugKanban_ = false;
    bool debugNetworkApi_ = false;
    int debugFlagRevision_ = 0;
};

} // namespace zinc::ui
