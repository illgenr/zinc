#include <QCoreApplication>
#include <QLoggingCategory>
#include <QTemporaryDir>

#include <catch2/catch_session.hpp>

// QProcess-based tests need a QCoreApplication; tests drive its event loop with QEventLoop.
int main(int argc, char** argv) {
    // Nothing here should reach a real Zinc's application API folder; the folder is created on demand.
    QTemporaryDir apiRuntime;
    if (!qEnvironmentVariableIsSet("ZINC_API_RUNTIME_DIR") && apiRuntime.isValid()) {
        qputenv("ZINC_API_RUNTIME_DIR", apiRuntime.path().toUtf8());
    }
    QCoreApplication app(argc, argv);
    QLoggingCategory::setFilterRules(QStringLiteral("qt.qml.usedbeforedeclared=false"));
    return Catch::Session().run(argc, argv);
}
