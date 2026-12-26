#include <Lyra/Utilities/Logger.h>

using namespace lyra;

ConsoleSink::ConsoleSink(usize capacity)
{
    resize(capacity);
}

void ConsoleSink::clear()
{
    for (auto& count : counts)
        count = 0;

    logs.clear();

    changed = true;
}

void ConsoleSink::resize(usize new_capacity)
{
    logs.resize(new_capacity);
    changed = true;
}

void ConsoleSink::append(LogLevel level, LogView component, String&& payload)
{
    ConsoleLog log;
    log.verbosity = level;
    log.component = component;
    log.payload   = std::move(payload);
    logs.push_back(log);
    counts.at(level)++;
    changed = true;
}

usize ConsoleSink::count(spdlog::level_t level) const
{
    return counts.at(level);
}

Ref<spdlog::sinks::stdout_color_sink_mt> lyra::get_stdout_sink()
{
    static auto sink = std::make_shared<spdlog::sinks::stdout_color_sink_mt>();
    return sink;
}

Ref<spdlog::sinks::stderr_color_sink_mt> lyra::get_stderr_sink()
{
    static auto sink = std::make_shared<spdlog::sinks::stderr_color_sink_mt>();
    return sink;
}

Ref<console_sink_mt> lyra::get_console_sink()
{
    static auto sink = std::make_shared<console_sink_mt>();
    return sink;
}

Logger lyra::create_logger(const String& name, LogLevel level)
{
    if (auto existing = spdlog::get(name)) {
        existing->set_level(level);
        return existing;
    }

    auto logger = std::make_shared<spdlog::logger>(name.c_str(),
        spdlog::sinks_init_list{
            get_stdout_sink(),
            get_console_sink(),
        });

    // pattern includes:
    // - timestamp (HH:MM:SS.mmm)
    // - thread ID
    // - log level (colored)
    // - logger name
    // - source file and line number
    // - the actual log message
    logger->set_pattern("[%H:%M:%S] [thread %t] [%^%l%$] [%n] %v");

    logger->set_level(level);
    spdlog::register_logger(logger);
    return logger;
}

Logger lyra::create_default_logger()
{
    auto logger = create_logger("Core", LogLevel::trace);
    spdlog::set_default_logger(logger);
    return logger;
}
