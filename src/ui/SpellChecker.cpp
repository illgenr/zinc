#include "ui/SpellChecker.hpp"

#include "ui/TextAnalysis.hpp"

#include <QFile>
#include <QQuickTextDocument>
#include <QRegularExpression>
#include <QDir>
#include <QFileInfo>
#include <QSettings>
#include <QStandardPaths>
#include <QDebug>
#include <QSet>
#include <QTextCursor>
#include <QTextDocument>
#ifdef ZINC_DESKTOP_SPELLCHECK
#include <nuspell/dictionary.hxx>
#include <nuspell/finder.hxx>
#include <future>
#include <sstream>
#endif
#include <memory>
#include <algorithm>

static void initializeDictionaryResources() {
#ifdef ZINC_DESKTOP_SPELLCHECK
    Q_INIT_RESOURCE(zinc_dictionaries);
#endif
}

namespace zinc::ui {
namespace {

#ifdef ZINC_DESKTOP_SPELLCHECK
std::shared_ptr<nuspell::Dictionary> loadDictionary(const QString& affPath, const QString& dicPath) {
    QFile aff(affPath), dic(dicPath);
    if (!aff.open(QIODevice::ReadOnly) || !dic.open(QIODevice::ReadOnly))
        throw nuspell::Dictionary_Loading_Error(SpellChecker::tr("Could not read both dictionary files.").toStdString());
    std::istringstream affStream(aff.readAll().toStdString());
    std::istringstream dicStream(dic.readAll().toStdString());
    auto engine = std::make_shared<nuspell::Dictionary>();
    engine->load_aff_dic(affStream, dicStream);
    return engine;
}
#endif

QStringList systemDictionaryDirectories() {
    QStringList result;
#ifdef ZINC_DESKTOP_SPELLCHECK
    std::vector<std::filesystem::path> paths;
    nuspell::append_default_dir_paths(paths);
    nuspell::append_libreoffice_dir_paths(paths);
    for (const auto& path : paths) {
#ifdef Q_OS_WIN
        const auto directory = QString::fromStdWString(path.native());
#else
        const auto directory = QString::fromUtf8(path.native());
#endif
        result.append(directory);
        // Older Myspell installations keep dictionaries in a dicts subfolder.
        if (QFileInfo(directory).fileName() == "myspell") result.append(QDir(directory).filePath("dicts"));
    }
#endif
    result.removeDuplicates();
    return result;
}

QVariantList words(const QString& text) {
    // Match URLs and inline code first, then collect only prose words.
    static const QRegularExpression pattern(QStringLiteral(
        R"(https?://\S+|www\.\S+|`[^`]*`|(\p{L}[\p{L}\p{M}]*(?:['’][\p{L}\p{M}]+)*))"));
    QVariantList result;
    auto matches = pattern.globalMatch(text);
    while (matches.hasNext()) {
        const auto match = matches.next();
        if (match.captured(1).isEmpty()) continue;
        // \p{L} includes Han and kana, which have no spaces between words and no dictionary here:
        // check only the runs in other scripts ("hello" in "今日はhelloです").
        const auto start = match.capturedStart(1);
        for (const auto& run : nonCjkRuns(match.capturedView(1))) {
            const auto word = text.mid(start + run.start, run.length);
            result.append(QVariantMap{{"start", start + run.start}, {"length", run.length}, {"text", word}});
        }
    }
    return result;
}

} // namespace

struct SpellChecker::Impl {
#ifdef ZINC_DESKTOP_SPELLCHECK
    using Engine = std::shared_ptr<nuspell::Dictionary>;
    Engine engine;
    std::shared_future<Engine> pending;
    quint64 generation = 0;

    // Takes a finished (or, when wait is set, unfinished) load as the active dictionary.
    nuspell::Dictionary* ready(bool wait) {
        if (pending.valid() && (wait || pending.wait_for(std::chrono::seconds(0)) == std::future_status::ready)) {
            engine = pending.get();
            pending = {};
        }
        return engine.get();
    }
#endif
};

namespace {

#ifdef ZINC_DESKTOP_SPELLCHECK
QVariantList misspellings(nuspell::Dictionary* engine, const QStringList& personalWords, const QString& text) {
    QVariantList result;
    if (!engine) return result;
    for (const auto& word : words(text)) {
        const auto text = word.toMap().value("text").toString();
        if (!personalWords.contains(text) && !engine->spell(text.toUtf8().toStdString())) result.append(word);
    }
    return result;
}
#endif

} // namespace

SpellChecker::SpellChecker(const QString& directory, QObject* parent)
    : SpellChecker(directory, systemDictionaryDirectories(), parent) {}

SpellChecker::SpellChecker(const QString& directory, const QStringList& searchDirectories, QObject* parent)
    : QObject(parent), m_impl(std::make_unique<Impl>()),
      m_directory(directory.isEmpty()
          ? QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/dictionaries"
          : directory), m_searchDirectories(searchDirectories) {
    initializeDictionaryResources();
    refreshDictionaries();
    const QSettings settings(m_directory + "/settings.ini", QSettings::IniFormat);
    selectDictionary(settings.value("dictionary", "en_US").toString(), false);
    if (m_currentDictionary.isEmpty()) selectDictionary("en_US", false);
}

SpellChecker::~SpellChecker() {
#ifdef ZINC_DESKTOP_SPELLCHECK
    // The loader posts back to this object, so it must finish first.
    if (m_impl->pending.valid()) m_impl->pending.wait();
#endif
}

SpellChecker& SpellChecker::instance() {
    static SpellChecker checker;
    return checker;
}

QUrl SpellChecker::dictionaryFolder() const {
    if (!m_dictionaryPath.startsWith(":/"))
        return QUrl::fromLocalFile(QFileInfo(m_dictionaryPath).absolutePath());
    QDir(m_directory).mkpath(".");
    return QUrl::fromLocalFile(QDir(m_directory).absolutePath());
}

bool SpellChecker::addWord(const QString& word) {
    const auto tokens = words(word);
    if (tokens.size() != 1 || tokens.first().toMap().value("text").toString() != word) return false;
    if (m_personalWords.contains(word)) return true;
    auto accepted = m_personalWords;
    accepted.append(word);
    QSettings settings(m_directory + "/settings.ini", QSettings::IniFormat);
    settings.setValue("words/" + m_currentDictionary, accepted);
    settings.sync();
    if (settings.status() != QSettings::NoError) {
        qWarning() << "Could not save personal spelling dictionary";
        return false;
    }
    m_personalWords = std::move(accepted);
    emit personalWordsChanged();
    return true;
}

void SpellChecker::refreshDictionaries() {
    QVariantList result{QVariantMap{{"id", "en_US"}, {"name", tr("English (US)")},
                                   {"path", ":/zinc/dictionaries/en_US.aff"}}};
    QSet<QString> seen;
    auto directories = m_searchDirectories;
    directories.prepend(m_directory);
    for (const auto& path : directories) {
        const QDir directory(path);
        const bool imported = directory.absolutePath() == QDir(m_directory).absolutePath();
        for (const auto& file : directory.entryInfoList({"*.aff"}, QDir::Files, QDir::Name)) {
            const auto name = file.completeBaseName();
            const QFileInfo dic(directory.filePath(name + ".dic"));
            const auto canonical = file.canonicalFilePath() + "\n" + dic.canonicalFilePath();
            if (!file.isReadable() || !dic.isFile() || !dic.isReadable() || seen.contains(canonical)) continue;
            if (imported && name == "en_US") continue;
            seen.insert(canonical);
            const auto id = imported ? name : file.absoluteFilePath();
            result.append(QVariantMap{{"id", id}, {"name", imported ? name : tr("%1 (installed)").arg(name)},
                                      {"path", file.absoluteFilePath()}});
        }
    }
    if (result == m_dictionaries) return;
    m_dictionaries = std::move(result);
    emit dictionariesChanged();
    if (!m_currentDictionary.isEmpty()
        && std::none_of(m_dictionaries.begin(), m_dictionaries.end(), [this](const QVariant& item) {
            return item.toMap().value("id").toString() == m_currentDictionary;
        })) setCurrentDictionary("en_US");
}

void SpellChecker::setCurrentDictionary(const QString& id) {
    selectDictionary(id, !m_currentDictionary.isEmpty());
}

void SpellChecker::selectDictionary(const QString& id, bool persist) {
    if (id == m_currentDictionary) return;
    const auto selected = std::find_if(m_dictionaries.begin(), m_dictionaries.end(), [&id](const QVariant& item) {
        return item.toMap().value("id").toString() == id;
    });
    if (selected == m_dictionaries.end()) return;
    const auto path = selected->toMap().value("path").toString();
#ifdef ZINC_DESKTOP_SPELLCHECK
    // Parsing a dictionary takes hundreds of milliseconds, so keep it off the UI thread.
    const auto generation = ++m_impl->generation;
    m_impl->pending = std::async(std::launch::async, [this, id, path, generation]() -> Impl::Engine {
        Impl::Engine engine;
        try {
            engine = loadDictionary(path, path.chopped(4) + ".dic");
        } catch (const nuspell::Dictionary_Loading_Error& error) {
            qWarning() << "Could not load spelling dictionary" << id << error.what();
        }
        QMetaObject::invokeMethod(this, [this, generation] { adoptLoadedDictionary(generation); },
                                  Qt::QueuedConnection);
        return engine;
    }).share();
#endif
    m_currentDictionary = id;
    m_dictionaryPath = path;
    if (persist) {
        QSettings settings(m_directory + "/settings.ini", QSettings::IniFormat);
        settings.setValue("dictionary", id);
    }
    const QSettings settings(m_directory + "/settings.ini", QSettings::IniFormat);
    m_personalWords = settings.value("words/" + id).toStringList();
    emit personalWordsChanged();
    emit dictionaryChanged();
}

void SpellChecker::adoptLoadedDictionary(quint64 generation) {
#ifdef ZINC_DESKTOP_SPELLCHECK
    if (generation != m_impl->generation) return;
    if (!m_impl->ready(true) && m_currentDictionary != "en_US") {
        selectDictionary("en_US", false);
        return;
    }
    emit dictionaryChanged();
#else
    Q_UNUSED(generation)
#endif
}

bool SpellChecker::dictionaryLoading() const {
#ifdef ZINC_DESKTOP_SPELLCHECK
    return m_impl->pending.valid();
#else
    return false;
#endif
}

QString SpellChecker::importDictionary(const QUrl& affFile) {
#ifdef ZINC_DESKTOP_SPELLCHECK
    const QFileInfo aff(affFile.toLocalFile());
    if (!affFile.isLocalFile() || aff.suffix() != "aff")
        return tr("Choose an .aff file with a matching .dic file in the same folder.");
    const auto id = aff.completeBaseName();
    const auto dic = aff.dir().filePath(id + ".dic");
    for (const auto& item : dictionaries()) {
        if (item.toMap().value("id").toString() == id)
            return tr("A dictionary named %1 is already installed.").arg(id);
    }
    try {
        auto engine = loadDictionary(aff.absoluteFilePath(), dic);
        QDir destination(m_directory);
        if (!destination.mkpath(".")) return tr("Could not create the dictionary folder.");
        const auto affTarget = destination.filePath(id + ".aff");
        const auto dicTarget = destination.filePath(id + ".dic");
        if (!QFile::copy(aff.absoluteFilePath(), affTarget)) return tr("Could not copy the dictionary file.");
        if (!QFile::copy(dic, dicTarget)) {
            QFile::remove(affTarget);
            return tr("Could not copy the dictionary file.");
        }
        ++m_impl->generation;
        m_impl->pending = {};
        m_impl->engine = std::move(engine);
        m_currentDictionary = id;
        m_dictionaryPath = affTarget;
        QSettings settings(m_directory + "/settings.ini", QSettings::IniFormat);
        settings.setValue("dictionary", id);
        m_personalWords = settings.value("words/" + id).toStringList();
        emit personalWordsChanged();
        refreshDictionaries();
        emit dictionaryChanged();
        return {};
    } catch (const nuspell::Dictionary_Loading_Error& error) {
        return tr("Could not load the dictionary: %1").arg(QString::fromUtf8(error.what()));
    }
#else
    Q_UNUSED(affFile)
    return tr("Dictionary import is available on desktop.");
#endif
}

QVariantList SpellChecker::check(const QString& text) const {
#ifdef ZINC_DESKTOP_SPELLCHECK
    return misspellings(m_impl->ready(true), m_personalWords, text);
#else
    Q_UNUSED(text)
    return {};
#endif
}

QVariantList SpellChecker::checkIfLoaded(const QString& text) const {
#ifdef ZINC_DESKTOP_SPELLCHECK
    return misspellings(m_impl->ready(false), m_personalWords, text);
#else
    Q_UNUSED(text)
    return {};
#endif
}

QVariantMap SpellChecker::wordAt(const QString& text, int position) const {
    for (const auto& value : words(text)) {
        const auto word = value.toMap();
        const int start = word.value("start").toInt();
        if (position >= start && position < start + word.value("length").toInt()) return word;
    }
    return {};
}

QStringList SpellChecker::suggestions(const QString& word) const {
#ifdef ZINC_DESKTOP_SPELLCHECK
    auto* engine = m_impl->ready(true);
    if (!engine || word.isEmpty() || m_personalWords.contains(word)) return {};
    const auto encoded = word.toUtf8().toStdString();
    if (engine->spell(encoded)) return {};
    QStringList result;
    std::vector<std::string> suggestions;
    engine->suggest(encoded, suggestions);
    for (const auto& suggestion : suggestions) {
        result.append(QString::fromUtf8(suggestion.data(), static_cast<int>(suggestion.size())));
        if (result.size() == 5) break;
    }
    return result;
#else
    Q_UNUSED(word)
    return {};
#endif
}

bool SpellChecker::replace(QQuickTextDocument* document, const QVariantMap& word,
                           const QString& replacement) const {
    if (!document || !document->textDocument() || word.isEmpty()) return false;
    auto* doc = document->textDocument();
    const int start = word.value("start").toInt();
    const int length = word.value("length").toInt();
    if (start < 0 || length <= 0 || start + length > doc->toPlainText().size()
        || doc->toPlainText().mid(start, length) != word.value("text").toString()) return false;
    QTextCursor cursor(doc);
    cursor.setPosition(start);
    cursor.setPosition(start + length, QTextCursor::KeepAnchor);
    cursor.beginEditBlock();
    cursor.insertText(replacement);
    cursor.endEditBlock();
    return true;
}

} // namespace zinc::ui
