#pragma once

#include <QObject>
#include <QString>

namespace zinc::ui {

class DataStore;

class DeveloperConsoleController : public QObject {
    Q_OBJECT
    Q_PROPERTY(DataStore* dataStore READ dataStore WRITE setDataStore NOTIFY dataStoreChanged)
    Q_PROPERTY(QString consoleText READ consoleText NOTIFY consoleTextChanged)
    Q_PROPERTY(QString logText READ logText NOTIFY logTextChanged)
    Q_PROPERTY(bool readWholeLogFile READ readWholeLogFile WRITE setReadWholeLogFile NOTIFY readWholeLogFileChanged)
    Q_PROPERTY(int logTailLineCount READ logTailLineCount WRITE setLogTailLineCount NOTIFY logTailLineCountChanged)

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

    Q_INVOKABLE int runCommand(const QString& commandText);
    Q_INVOKABLE void clearConsole();
    Q_INVOKABLE void refreshLog();

signals:
    void dataStoreChanged();
    void consoleTextChanged();
    void logTextChanged();
    void readWholeLogFileChanged();
    void logTailLineCountChanged();

private:
    DataStore* dataStore_ = nullptr;
    QString consoleText_;
    QString logText_;
    bool readWholeLogFile_ = false;
    int logTailLineCount_ = 500;
};

} // namespace zinc::ui
