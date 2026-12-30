#include "logger.hpp"

#include <cstdlib>

#include <sstream>

namespace vkPost
{

    Logger::Logger() : m_minLevel(getMinLogLevel())
    {
        if (m_minLevel != LogLevel::None)
        {
            std::string filename = getFileName();
            if (filename == "stderr")
            {
                m_outStream = std::unique_ptr<std::ostream, std::function<void(std::ostream*)>>(&std::cerr, [](std::ostream*) {});
            }
            else if (filename == "stdout")
            {
                m_outStream = std::unique_ptr<std::ostream, std::function<void(std::ostream*)>>(&std::cout, [](std::ostream*) {});
            }
            else
            {
                m_outStream = std::unique_ptr<std::ostream, std::function<void(std::ostream*)>>(new std::ofstream(filename),
                                                                                                [](std::ostream* os) { delete os; });
            }
        }
    }

    Logger::~Logger()
    {
    }

    void Logger::trace(const std::string& message)
    {
        s_instance.emitMsg(LogLevel::Trace, message);
    }

    void Logger::debug(const std::string& message)
    {
        s_instance.emitMsg(LogLevel::Debug, message);
    }

    void Logger::info(const std::string& message)
    {
        s_instance.emitMsg(LogLevel::Info, message);
    }

    void Logger::warn(const std::string& message)
    {
        s_instance.emitMsg(LogLevel::Warn, message);
    }

    void Logger::err(const std::string& message)
    {
        s_instance.emitMsg(LogLevel::Error, message);
    }

    void Logger::log(LogLevel level, const std::string& message)
    {
        s_instance.emitMsg(level, message);
    }

    void Logger::emitMsg(LogLevel level, const std::string& message)
    {
        const bool shown = level >= m_minLevel && m_minLevel != LogLevel::None;
        if (!shown && level < LogLevel::Info)
            return;

        std::lock_guard<std::recursive_mutex> lock(m_mutex);

        static std::array<const char*, 5> s_prefixes = {{"vkPost trace: ", "vkPost debug: ", "vkPost info:  ", "vkPost warn:  ", "vkPost err:   "}};

        const char* prefix = s_prefixes.at(static_cast<uint32_t>(level));

        std::stringstream stream(message);
        std::string       line;

        while (std::getline(stream, line, '\n'))
        {
            if (shown)
            {
                // in one piece: the game's threads write to the same place
                const std::string whole = prefix + line + '\n';
                m_outStream->write(whole.data(), std::streamsize(whole.size()));
                m_outStream->flush();
            }
            if (level >= LogLevel::Info)
                keep(prefix + line);
        }
    }

    void Logger::keep(const std::string& line)
    {
        if (m_first.size() < 100)
        {
            m_first.push_back(line);
            return;
        }
        m_latest.push_back(line);
        if (m_latest.size() > 200)
        {
            m_latest.pop_front();
            m_dropped++;
        }
    }

    void Logger::remember(const std::string& message)
    {
        std::lock_guard<std::recursive_mutex> lock(s_instance.m_mutex);
        s_instance.keep(message);
    }

    std::string Logger::remembered()
    {
        std::lock_guard<std::recursive_mutex> lock(s_instance.m_mutex);
        std::string                           text;
        for (const std::string& line : s_instance.m_first)
            text += line + "\n";
        if (s_instance.m_dropped)
            text += "... " + std::to_string(s_instance.m_dropped) + " more ...\n";
        for (const std::string& line : s_instance.m_latest)
            text += line + "\n";
        return text;
    }

    LogLevel Logger::getMinLogLevel()
    {
        const std::array<std::pair<const char*, LogLevel>, 6> logLevels = {{
            {"trace", LogLevel::Trace},
            {"debug", LogLevel::Debug},
            {"info", LogLevel::Info},
            {"warn", LogLevel::Warn},
            {"error", LogLevel::Error},
            {"none", LogLevel::None},
        }};

        const char* envVar = getenv("VKPOST_LOG_LEVEL");

        const std::string logLevelStr = envVar ? envVar : "";

        for (const auto& pair : logLevels)
        {
            if (logLevelStr == pair.first)
                return pair.second;
        }

        return LogLevel::Info;
    }

    std::string Logger::getFileName()
    {
        const char* envVar = getenv("VKPOST_LOG_FILE");

        std::string filename = envVar ? envVar : "";

        if (filename.empty())
        {
            filename = "stderr";
        }

        return filename;
    }

} // namespace vkPost
