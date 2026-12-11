#pragma once

#include <QByteArray>
#include <QObject>

#include <atomic>
#include <thread>

namespace zinc::mcp {

class StdioTransport final : public QObject {
    Q_OBJECT

public:
    explicit StdioTransport(QObject* parent = nullptr);
    ~StdioTransport() override;

    StdioTransport(const StdioTransport&) = delete;
    StdioTransport& operator=(const StdioTransport&) = delete;

    void start();
    void stop();

    [[nodiscard]] bool writeLine(const QByteArray& bytes);

signals:
    void lineReceived(const QByteArray& line);
    void oversizedLineReceived();
    void eofReceived();

private:
    void readerLoop();

    std::atomic<bool> stopRequested_{false};
    std::thread readerThread_;
#if !defined(Q_OS_WIN)
    int wakePipe_[2]{-1, -1};
#endif
};

} // namespace zinc::mcp
