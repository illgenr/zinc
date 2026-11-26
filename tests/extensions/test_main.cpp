#include <QCoreApplication>
#include <QLoggingCategory>

#include <catch2/catch_session.hpp>

// QProcess-based tests need a QCoreApplication; tests drive its event loop with QEventLoop.
int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    QLoggingCategory::setFilterRules(QStringLiteral("qt.qml.usedbeforedeclared=false"));
    return Catch::Session().run(argc, argv);
}
