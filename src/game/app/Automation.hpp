// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Drives the game from a text script for automated play-tests, as HillRush's Automation does, and writes the
// telemetry. A script has one command per line, and '#' starts a comment:
//   wait <frames>      let that many frames be made
//   screenshot <name>  capture the next frame, after its HUD, as <screenshot dir>/<name>.png
//   log <text>         write the text to the log
//   quit               end the run before another frame is made
// An unknown command or a bad argument fails the load, and App::run exits 2.
//
// --telemetry FILE writes one JSON line per frame, {"frame", "t", "screen", ...} with the screen's telemetry() fields
// merged in, and then a last line {"summary": {"frames", "gl_errors", "gl_renderer", "gl_version", "framebuffer",
// "exit", ...}} with the screen's finish() fields.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

namespace kr::game {

class App;
class Screen;

struct ScriptCommand {
    std::string op;  // wait, screenshot, log or quit
    std::string arg; // screenshot: the name; log: the text
    int frames = 0;  // wait: how many frames
    int line = 0;    // its line in the script, from 1
};

// Reads a whole script into `out`. False, with `error` naming the line, on an unknown command or a bad argument.
[[nodiscard]] bool parseScript(std::string_view text, std::vector<ScriptCommand>& out, std::string& error);

// `text` as a JSON string: quoted, with quotes, backslashes and control characters escaped.
[[nodiscard]] std::string jsonString(std::string_view text);
// The JSON object `object` with the members of the JSON object `more` after its own.
[[nodiscard]] std::string jsonMerge(std::string_view object, std::string_view more);

class Automation {
  public:
    explicit Automation(App& app);
    ~Automation();
    Automation(const Automation&) = delete;
    Automation& operator=(const Automation&) = delete;

    // Reads the script and opens the telemetry file; an empty path means none. False, with the reason logged, when the
    // script cannot be read or has an error, or the telemetry file cannot be written.
    [[nodiscard]] bool load(const std::string& scriptPath, const std::string& telemetryPath);
    // Runs the commands that are due now, before the next frame, with App::frame() frames made.
    void beforeFrame();
    // Writes the telemetry line of the frame just made.
    void afterFrame(const Screen& screen);
    // Writes the summary line, whose JSON object is `fields`, and closes the telemetry file.
    void finish(std::string_view fields);
    // Commands that could not do what they asked; App::run exits 3 if there were any. (Task 1b's wait-synced is the
    // first command that can fail.)
    [[nodiscard]] int failures() const { return failures_; }

  private:
    App& app_;
    std::vector<ScriptCommand> commands_;
    size_t next_ = 0;
    uint64_t waitUntil_ = 0; // the next command runs once this many frames have been made
    int failures_ = 0;
    double seconds_ = 0.0;
    std::FILE* telemetry_ = nullptr;
};

} // namespace kr::game
