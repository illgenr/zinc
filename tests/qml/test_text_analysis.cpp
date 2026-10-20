#include <catch2/catch_test_macros.hpp>

#include <QFile>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QUrl>
#include <memory>

#include "ui/DataStore.hpp"
#include "ui/TextAnalysis.hpp"
#include "ui/qml_types.hpp"

using zinc::ui::countWords;
using zinc::ui::isCjkCharacter;

namespace {

QString readAll(const QString& path) {
    QFile file(path);
    REQUIRE(file.open(QIODevice::ReadOnly));
    return QString::fromUtf8(file.readAll());
}

} // namespace

TEST_CASE("isCjkCharacter covers Han, kana and Hangul", "[i18n][text-analysis]") {
    for (const char32_t c : {U'今', U'々', U'ひ', U'カ', U'ー', U'ｶ', U'ｰ', U'한', U'ㄅ'}) {
        CAPTURE(uint(c));
        CHECK(isCjkCharacter(c));
    }
    for (const char32_t c : {U'a', U'Z', U'é', U'Ж', U'1', U' ', U'　', U'。', U'、', U'／', U'😀'}) {
        CAPTURE(uint(c));
        CHECK_FALSE(isCjkCharacter(c));
    }
}

TEST_CASE("countWords counts spaced words and each Japanese character", "[i18n][text-analysis]") {
    CHECK(countWords(u"") == 0);
    CHECK(countWords(u"   \n\t") == 0);
    CHECK(countWords(u"Hello world, it's 3.5 ok") == 5);
    // Markdown markers and punctuation are not words.
    CHECK(countWords(u"# Heading\n- [ ] todo --- *") == 2);
    // Japanese has no spaces between words: like word processors, each Han or kana character is one word.
    CHECK(countWords(u"今日は良い天気です。") == 9);
    CHECK(countWords(u"コンピューター") == 7);
    CHECK(countWords(u"今日はhelloです") == 6);
    CHECK(countWords(u"日本語　テキスト") == 7);
    // Korean separates words with spaces.
    CHECK(countWords(u"한국어 문장 입니다") == 3);
}

TEST_CASE("QML: editors count words with TextAnalysis", "[qml][i18n][text-analysis]") {
    zinc::ui::registerQmlTypes();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQuick
        import zinc
        QtObject {
            property int japanese: TextAnalysis.wordCount("今日はhelloです")
            property int english: TextAnalysis.wordCount("two words")
        }
    )", QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/TextAnalysisHost.qml")));
    INFO(component.errorString().toStdString());
    std::unique_ptr<QObject> host(component.create());
    REQUIRE(host);
    CHECK(host->property("japanese").toInt() == 6);
    CHECK(host->property("english").toInt() == 2);

    for (const auto* path : {":/qt/qml/zinc/qml/components/BlockEditor.qml", ":/qt/qml/zinc/qml/components/MarkdownEditor.qml"}) {
        CAPTURE(path);
        const auto source = readAll(QString::fromLatin1(path));
        CHECK(source.contains(QStringLiteral("return TextAnalysis.wordCount(text)")));
        CHECK_FALSE(source.contains(QStringLiteral("split(/\\s+/).length")));
    }
}

TEST_CASE("Search finds Japanese text in titles and page bodies", "[i18n][search][datastore]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    const auto pageId = store.createPage(QStringLiteral("買い物リスト"), QString(), QString(), 0, 0);
    REQUIRE_FALSE(pageId.isEmpty());
    REQUIRE(store.savePageContentMarkdown(pageId, QStringLiteral("今日は良い天気です。\n\n- [ ] 牛乳とコーヒー豆")));

    const auto hitsFor = [&](const QString& query) {
        QVariantList hits;
        for (const auto& value : store.searchPages(query)) {
            if (value.toMap().value(QStringLiteral("pageId")).toString() == pageId) hits.append(value);
        }
        return hits;
    };
    // Title match.
    REQUIRE_FALSE(hitsFor(QStringLiteral("リスト")).isEmpty());
    // Body substrings without spaces around them, in kanji, kana and katakana.
    for (const auto& query : {QStringLiteral("天気"), QStringLiteral("良い"), QStringLiteral("コーヒー"), QStringLiteral("牛乳と")}) {
        CAPTURE(query.toStdString());
        const auto hits = hitsFor(query);
        REQUIRE_FALSE(hits.isEmpty());
        CHECK(hits.first().toMap().value(QStringLiteral("snippet")).toString().contains(query));
    }
    CHECK(hitsFor(QStringLiteral("天気予報")).isEmpty());
    store.deletePage(pageId);
}
