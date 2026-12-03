#pragma once

#include <QCoreApplication>
#include <QLockFile>
#include <QString>
#include <memory>

namespace zinc::ui {

class WorkspaceDirectory {
    Q_DECLARE_TR_FUNCTIONS(WorkspaceDirectory)

public:
    enum class OpenMode { CreateOrOpen, ExistingOnly };

    static std::unique_ptr<WorkspaceDirectory> open(const QString& directory,
                                                    QString& error,
                                                    bool legacyMigration = false,
                                                    OpenMode mode = OpenMode::CreateOrOpen);
    static std::unique_ptr<WorkspaceDirectory> openExisting(const QString& directory, QString& error);
    QString rootPath() const { return m_root; }
    QString storageId() const { return m_storageId; }
    QString databasePath() const;
    QString attachmentsPath() const;
    bool validate(QString& error) const;

private:
    WorkspaceDirectory(QString root, QString storageId, std::unique_ptr<QLockFile> lock);
    QString m_root;
    QString m_storageId;
    std::unique_ptr<QLockFile> m_lock;
};

} // namespace zinc::ui
