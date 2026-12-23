#include "platform/logging/Logger.hpp"

#include "utilities/Json.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <iostream>
#include <regex>

namespace titans::platform {

namespace {

std::string formatUtcTimestamp() {
    const auto now = std::chrono::system_clock::now();
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                        now.time_since_epoch()) %
                    1000;
    const std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm utc{};
    gmtime_r(&tt, &utc);

    char buf[64];
    std::snprintf(buf,
                  sizeof(buf),
                  "%04d-%02d-%02dT%02d:%02d:%02d.%03dZ",
                  utc.tm_year + 1900,
                  utc.tm_mon + 1,
                  utc.tm_mday,
                  utc.tm_hour,
                  utc.tm_min,
                  utc.tm_sec,
                  static_cast<int>(ms.count()));
    return std::string(buf);
}

std::string toLowerCopy(std::string_view sv) {
    std::string out(sv);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return out;
}

bool isSensitiveKey(std::string_view key) {
    const std::string lower = toLowerCopy(key);
    return lower.find("key") != std::string::npos ||
           lower.find("secret") != std::string::npos ||
           lower.find("token") != std::string::npos ||
           lower.find("password") != std::string::npos ||
           lower.find("iv_mask") != std::string::npos ||
           lower.find("aes_iv") != std::string::npos ||
           lower.find("auth_blob") != std::string::npos;
}

std::string formatPlain(const LogRecord& rec) {
    std::string line = "[" + rec.timestampUtc + "] [" + toString(rec.level) + "] [" + rec.module + "] " + rec.message;
    if (!rec.context.empty()) {
        line += " {";
        bool first = true;
        for (const auto& [k, v] : rec.context) {
            if (!first) line += ", ";
            first = false;
            line += k + "=" + v;
        }
        line += "}";
    }
    return line;
}

std::string formatJson(const LogRecord& rec) {
    util::Json root = util::Json::object();
    root["timestamp"] = rec.timestampUtc;
    root["level"] = toString(rec.level);
    root["module"] = rec.module;
    root["message"] = rec.message;
    if (!rec.context.empty()) {
        util::Json ctx = util::Json::object();
        for (const auto& [k, v] : rec.context) {
            ctx[k] = v;
        }
        root["context"] = std::move(ctx);
    }
    return root.dump();
}

} // namespace

std::string toString(LogLevel level) {
    switch (level) {
        case LogLevel::Trace: return "trace";
        case LogLevel::Debug: return "debug";
        case LogLevel::Info:  return "info";
        case LogLevel::Warn:  return "warn";
        case LogLevel::Error: return "error";
        case LogLevel::Fatal: return "fatal";
    }
    return "info";
}

std::optional<LogLevel> parseLogLevel(std::string_view text) {
    const std::string lower = toLowerCopy(text);
    if (lower == "trace") return LogLevel::Trace;
    if (lower == "debug") return LogLevel::Debug;
    if (lower == "info")  return LogLevel::Info;
    if (lower == "warn" || lower == "warning") return LogLevel::Warn;
    if (lower == "error") return LogLevel::Error;
    if (lower == "fatal") return LogLevel::Fatal;
    return std::nullopt;
}

Logger& Logger::instance() {
    static Logger inst;
    return inst;
}

void Logger::setLevel(LogLevel level) noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    minLevel_ = level;
}

LogLevel Logger::level() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return minLevel_;
}

void Logger::setJsonOutput(bool enabled) noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    jsonOutput_ = enabled;
}

bool Logger::jsonOutput() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return jsonOutput_;
}

void Logger::setConsoleOutput(bool enabled) noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    consoleOutput_ = enabled;
}

void Logger::setSink(SinkCallback sink) {
    std::lock_guard<std::mutex> lock(mutex_);
    sink_ = std::move(sink);
}

void Logger::setRedactor(RedactorCallback redactor) {
    std::lock_guard<std::mutex> lock(mutex_);
    redactor_ = redactor ? std::move(redactor) : RedactorCallback(defaultRedact);
}

void Logger::resetDefaults() {
    std::lock_guard<std::mutex> lock(mutex_);
    minLevel_ = LogLevel::Info;
    jsonOutput_ = false;
    consoleOutput_ = true;
    sink_ = nullptr;
    redactor_ = defaultRedact;
}

std::string Logger::defaultRedact(std::string_view input) {
    std::string out(input);

    static const std::regex kPemPrivateKey(
        R"(-----BEGIN [A-Z0-9 ]*PRIVATE KEY-----[\s\S]*?-----END [A-Z0-9 ]*PRIVATE KEY-----)");
    out = std::regex_replace(out, kPemPrivateKey, "[REDACTED_PRIVATE_KEY]");

    static const std::regex kKeyValSecret(
        R"(((?:aes_?key|aes_?iv_?mask|private_?key|auth_?token|secret)["']?\s*[:=]\s*["']?)([A-Za-z0-9+/=_-]{8,}))",
        std::regex::icase);
    out = std::regex_replace(out, kKeyValSecret, "$1[REDACTED]");

    return out;
}

void Logger::log(LogLevel level,
                 std::string_view module,
                 std::string_view message,
                 const std::map<std::string, std::string>& context) {
    SinkCallback sinkCopy;
    bool printConsole = false;
    bool useJson = false;
    RedactorCallback redactorCopy;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (static_cast<int>(level) < static_cast<int>(minLevel_)) {
            return;
        }
        sinkCopy = sink_;
        printConsole = consoleOutput_;
        useJson = jsonOutput_;
        redactorCopy = redactor_;
    }

    LogRecord rec;
    rec.timestampUtc = formatUtcTimestamp();
    rec.level = level;
    rec.module = std::string(module);
    rec.message = redactorCopy ? redactorCopy(message) : std::string(message);

    for (const auto& [k, v] : context) {
        if (isSensitiveKey(k)) {
            rec.context[k] = "[REDACTED]";
        } else {
            rec.context[k] = redactorCopy ? redactorCopy(v) : v;
        }
    }

    const std::string formatted = useJson ? formatJson(rec) : formatPlain(rec);
    if (printConsole) {
        std::lock_guard<std::mutex> lock(mutex_);
        std::clog << formatted << '\n';
    }
    if (sinkCopy) {
        sinkCopy(rec, formatted);
    }
}

void Logger::trace(std::string_view module, std::string_view message, const std::map<std::string, std::string>& context) {
    log(LogLevel::Trace, module, message, context);
}

void Logger::debug(std::string_view module, std::string_view message, const std::map<std::string, std::string>& context) {
    log(LogLevel::Debug, module, message, context);
}

void Logger::info(std::string_view module, std::string_view message, const std::map<std::string, std::string>& context) {
    log(LogLevel::Info, module, message, context);
}

void Logger::warn(std::string_view module, std::string_view message, const std::map<std::string, std::string>& context) {
    log(LogLevel::Warn, module, message, context);
}

void Logger::error(std::string_view module, std::string_view message, const std::map<std::string, std::string>& context) {
    log(LogLevel::Error, module, message, context);
}

void Logger::fatal(std::string_view module, std::string_view message, const std::map<std::string, std::string>& context) {
    log(LogLevel::Fatal, module, message, context);
}

} // namespace titans::platform
