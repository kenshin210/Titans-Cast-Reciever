#pragma once

#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

namespace titans::platform {

enum class LogLevel {
    Trace = 0,
    Debug = 1,
    Info = 2,
    Warn = 3,
    Error = 4,
    Fatal = 5
};

[[nodiscard]] std::string toString(LogLevel level);
[[nodiscard]] std::optional<LogLevel> parseLogLevel(std::string_view text);

struct LogRecord {
    std::string timestampUtc;
    LogLevel level = LogLevel::Info;
    std::string module;
    std::string message;
    std::map<std::string, std::string> context;
};

class Logger {
public:
    using SinkCallback = std::function<void(const LogRecord&, const std::string& formattedLine)>;
    using RedactorCallback = std::function<std::string(std::string_view)>;

    static Logger& instance();

    void setLevel(LogLevel level) noexcept;
    [[nodiscard]] LogLevel level() const noexcept;

    void setJsonOutput(bool enabled) noexcept;
    [[nodiscard]] bool jsonOutput() const noexcept;

    void setConsoleOutput(bool enabled) noexcept;
    void setSink(SinkCallback sink);
    void setRedactor(RedactorCallback redactor);
    void resetDefaults();

    void log(LogLevel level,
             std::string_view module,
             std::string_view message,
             const std::map<std::string, std::string>& context = {});

    void trace(std::string_view module, std::string_view message, const std::map<std::string, std::string>& context = {});
    void debug(std::string_view module, std::string_view message, const std::map<std::string, std::string>& context = {});
    void info(std::string_view module, std::string_view message, const std::map<std::string, std::string>& context = {});
    void warn(std::string_view module, std::string_view message, const std::map<std::string, std::string>& context = {});
    void error(std::string_view module, std::string_view message, const std::map<std::string, std::string>& context = {});
    void fatal(std::string_view module, std::string_view message, const std::map<std::string, std::string>& context = {});

    [[nodiscard]] static std::string defaultRedact(std::string_view input);

private:
    Logger() = default;

    mutable std::mutex mutex_;
    LogLevel minLevel_ = LogLevel::Info;
    bool jsonOutput_ = false;
    bool consoleOutput_ = true;
    SinkCallback sink_;
    RedactorCallback redactor_ = defaultRedact;
};

} // namespace titans::platform
