// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "game/app/Automation.hpp"

#include "core/Log.hpp"
#include "game/app/App.hpp"
#include "game/app/Screen.hpp"

#include <array>
#include <charconv>
#include <fstream>
#include <iterator>
#include <system_error>

namespace kr::game {

namespace {

constexpr std::string_view kSpace = " \t\r";

std::string_view trim(std::string_view text)
{
    const size_t first = text.find_first_not_of(kSpace);
    if (first == std::string_view::npos) {
        return {};
    }
    return text.substr(first, text.find_last_not_of(kSpace) - first + 1);
}

// The members of a JSON object: the text between its braces. Text that is not an object is kept as it is, so the line
// it ends up in fails to parse where it is read, rather than losing it quietly.
std::string_view members(std::string_view object)
{
    object = trim(object);
    if (object.size() >= 2 && object.front() == '{' && object.back() == '}') {
        return trim(object.substr(1, object.size() - 2));
    }
    return object;
}

// Reads the command on one line of a script, which is neither blank nor a comment. False, with `error`, if it is not
// one.
bool parseLine(std::string_view text, ScriptCommand& command, std::string& error)
{
    const size_t opEnd = text.find_first_of(kSpace);
    command.op = text.substr(0, opEnd);
    const std::string_view arg = opEnd == std::string_view::npos ? std::string_view{} : trim(text.substr(opEnd));
    if (command.op == "wait") {
        const char* const end = arg.data() + arg.size();
        const auto [stop, status] = std::from_chars(arg.data(), end, command.frames);
        if (arg.empty() || status != std::errc{} || stop != end || command.frames < 0) {
            error = "wait takes a number of frames, 0 or more";
            return false;
        }
    } else if (command.op == "screenshot") {
        if (arg.empty() || arg.find_first_of(kSpace) != std::string_view::npos) {
            error = "screenshot takes one name";
            return false;
        }
        command.arg = arg;
    } else if (command.op == "log") {
        command.arg = arg;
    } else if (command.op == "quit") {
        if (!arg.empty()) {
            error = "quit takes nothing";
            return false;
        }
    } else {
        error = "unknown command '" + command.op + "'";
        return false;
    }
    return true;
}

} // namespace

bool parseScript(std::string_view text, std::vector<ScriptCommand>& out, std::string& error)
{
    out.clear();
    for (int line = 1; !text.empty(); ++line) {
        const size_t newline = text.find('\n');
        std::string_view code = text.substr(0, newline);
        text = newline == std::string_view::npos ? std::string_view{} : text.substr(newline + 1);
        code = trim(code.substr(0, code.find('#')));
        if (code.empty()) {
            continue;
        }
        ScriptCommand command;
        command.line = line;
        if (!parseLine(code, command, error)) {
            error = "line " + std::to_string(line) + ": " + error;
            return false;
        }
        out.push_back(std::move(command));
    }
    return true;
}

std::string jsonString(std::string_view text)
{
    constexpr std::string_view kHex = "0123456789abcdef";
    std::string quoted = "\"";
    for (const char c : text) {
        const auto byte = static_cast<unsigned char>(c);
        if (c == '"' || c == '\\') {
            quoted += '\\';
            quoted += c;
        } else if (byte < 0x20) {
            quoted += "\\u00";
            quoted += kHex[byte >> 4];
            quoted += kHex[byte & 0xF];
        } else {
            quoted += c;
        }
    }
    quoted += '"';
    return quoted;
}

std::string jsonMerge(std::string_view object, std::string_view more)
{
    const std::string_view first = members(object), second = members(more);
    std::string merged = "{";
    merged += first;
    if (!first.empty() && !second.empty()) {
        merged += ',';
    }
    merged += second;
    merged += '}';
    return merged;
}

Automation::Automation(App& app) : app_(app) {}

Automation::~Automation()
{
    if (telemetry_ != nullptr) {
        std::fclose(telemetry_);
    }
}

bool Automation::load(const std::string& scriptPath, const std::string& telemetryPath)
{
    if (!scriptPath.empty()) {
        std::ifstream file(scriptPath, std::ios::binary);
        if (!file.is_open()) {
            KR_LOG_ERROR("--script %s: cannot read it", scriptPath.c_str());
            return false;
        }
        const std::string text(std::istreambuf_iterator<char>(file), {});
        std::string error;
        if (!parseScript(text, commands_, error)) {
            KR_LOG_ERROR("--script %s: %s", scriptPath.c_str(), error.c_str());
            return false;
        }
        KR_LOG_INFO("automation: %zu commands from %s", commands_.size(), scriptPath.c_str());
    }
    if (!telemetryPath.empty()) {
        // Binary, so that Windows writes the same \n line ends.
        telemetry_ = std::fopen(telemetryPath.c_str(), "wb");
        if (telemetry_ == nullptr) {
            KR_LOG_ERROR("--telemetry %s: cannot write it", telemetryPath.c_str());
            return false;
        }
    }
    return true;
}

void Automation::beforeFrame()
{
    const uint64_t made = app_.frame();
    while (next_ < commands_.size() && made >= waitUntil_) {
        const ScriptCommand& command = commands_[next_++];
        if (command.op == "wait") {
            waitUntil_ = made + static_cast<uint64_t>(command.frames);
        } else if (command.op == "screenshot") {
            app_.requestScreenshot(command.arg);
            waitUntil_ = made + 1; // the next frame is the one captured: nothing else happens before it
        } else if (command.op == "log") {
            KR_LOG_INFO("script line %d: %s", command.line, command.arg.c_str());
        } else { // quit: parseScript let nothing else through
            app_.quit();
            return;
        }
    }
}

void Automation::afterFrame(const Screen& screen)
{
    seconds_ += static_cast<double>(app_.frameSeconds());
    if (telemetry_ == nullptr) {
        return;
    }
    // Fixed notation through to_chars, never printf's %f: the same digits on Linux and MinGW.
    std::array<char, 32> t{};
    char* const tEnd = std::to_chars(t.data(), t.data() + t.size(), seconds_, std::chars_format::fixed, 4).ptr;
    const std::string head = "{\"frame\":" + std::to_string(app_.frame()) + ",\"t\":" + std::string(t.data(), tEnd) +
                             ",\"screen\":" + jsonString(screen.name()) + "}";
    const std::string line = jsonMerge(head, screen.telemetry()) + "\n";
    std::fputs(line.c_str(), telemetry_);
}

void Automation::finish(std::string_view fields)
{
    if (telemetry_ == nullptr) {
        return;
    }
    const std::string line = "{\"summary\":" + std::string(fields) + "}\n";
    std::fputs(line.c_str(), telemetry_);
    if (std::fclose(telemetry_) != 0) {
        KR_LOG_WARN("--telemetry: could not finish writing the file");
    }
    telemetry_ = nullptr;
}

} // namespace kr::game
