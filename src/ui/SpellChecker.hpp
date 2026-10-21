#pragma once

#include <QObject>
#include <QStringList>
#include <QVariantList>
#include <QUrl>
#include <memory>

class QQuickTextDocument;

namespace zinc::ui {

class SpellChecker : public QObject {
    Q_OBJECT
    Q_PROPERTY(QUrl dictionaryFolder READ dictionaryFolder NOTIFY dictionaryChanged)
    Q_PROPERTY(QStringList personalWords READ personalWords NOTIFY personalWordsChanged)
    Q_PROPERTY(QVariantList dictionaries READ dictionaries NOTIFY dictionariesChanged)
    Q_PROPERTY(QString currentDictionary READ currentDictionary WRITE setCurrentDictionary NOTIFY dictionaryChanged)
public:
    explicit SpellChecker(const QString& directory = QString(), QObject* parent = nullptr);
    SpellChecker(const QString& directory, const QStringList& searchDirectories, QObject* parent = nullptr);
    ~SpellChecker() override;
    static SpellChecker& instance();
    QVariantList dictionaries() const { return m_dictionaries; }
    Q_INVOKABLE void refreshDictionaries();
    QUrl dictionaryFolder() const;
    QStringList personalWords() const { return m_personalWords; }
    Q_INVOKABLE bool addWord(const QString& word);
    QString currentDictionary() const { return m_currentDictionary; }
    void setCurrentDictionary(const QString& id);
    // Returns an error message, or an empty string on success.
    Q_INVOKABLE QString importDictionary(const QUrl& affFile);

    // Waits for a dictionary that is still loading.
    Q_INVOKABLE QVariantList check(const QString& text) const;
    // Returns no misspellings until the dictionary has loaded.
    QVariantList checkIfLoaded(const QString& text) const;
    bool dictionaryLoading() const;
    Q_INVOKABLE QVariantMap wordAt(const QString& text, int position) const;
    Q_INVOKABLE QStringList suggestions(const QString& word) const;
    Q_INVOKABLE bool replace(QQuickTextDocument* document, const QVariantMap& word,
                            const QString& replacement) const;
signals:
    void dictionariesChanged();
    void dictionaryChanged();
    void personalWordsChanged();
private:
    void selectDictionary(const QString& id, bool persist);
    void adoptLoadedDictionary(quint64 generation);
    struct Impl;
    std::unique_ptr<Impl> m_impl;
    QString m_directory;
    QString m_currentDictionary;
    QString m_dictionaryPath;
    QStringList m_searchDirectories;
    QVariantList m_dictionaries;
    QStringList m_personalWords;
};

} // namespace zinc::ui
