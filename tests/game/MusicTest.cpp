// SPDX-FileCopyrightText: 2026 Kart Rush contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The music (M6 D19), heard only as sample buffers: no test opens an audio device (rule P9). With KR_DUMP_AUDIO=DIR
// set, the last case writes every effect, the engine loop and every track as WAV files into DIR, for the owner to
// listen to off-line.
#include "game/audio/Music.hpp"

#include "game/audio/Synth.hpp"
#include "sim/world/Arenas.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <doctest/doctest.h>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using kr::game::composeTrack;
using kr::game::MusicBuffer;
using kr::game::MusicTrack;

namespace {

constexpr int kRate = 44100;
constexpr std::array<MusicTrack, 5> kTracks{MusicTrack::Menu, MusicTrack::Arena1, MusicTrack::Arena2,
                                            MusicTrack::Arena3, MusicTrack::FinalMinute};
static_assert(kTracks.size() == static_cast<size_t>(MusicTrack::Count));

// Composed once per run at the mixer's rate: the property cases share them.
const MusicBuffer& track(MusicTrack t)
{
    static const std::array<MusicBuffer, kTracks.size()> all = [] {
        std::array<MusicBuffer, kTracks.size()> tracks;
        for (const MusicTrack each : kTracks) {
            tracks[static_cast<size_t>(each)] = composeTrack(each, kRate);
        }
        return tracks;
    }();
    return all[static_cast<size_t>(t)];
}

std::vector<int16_t> channel(const MusicBuffer& b, size_t c)
{
    std::vector<int16_t> out;
    for (size_t i = c; i < b.stereo.size(); i += 2) {
        out.push_back(b.stereo[i]);
    }
    return out;
}

double rmsOf(const std::vector<int16_t>& s)
{
    double sum = 0.0;
    for (const int16_t x : s) {
        sum += static_cast<double>(x) * x;
    }
    return s.empty() ? 0.0 : std::sqrt(sum / static_cast<double>(s.size())) / 32767.0;
}

size_t framesFor(const MusicBuffer& b, int rate)
{
    return b.bpm > 0 ? static_cast<size_t>(std::llround(b.bars * 4 * 60.0 * rate / b.bpm)) : 0;
}

// A 16-bit PCM WAV file.
bool writeWav(const std::filesystem::path& file, const std::vector<int16_t>& samples, int channels, int rate)
{
    std::string bytes;
    const auto put = [&bytes](uint32_t v, int n) {
        for (int i = 0; i < n; ++i) {
            bytes.push_back(static_cast<char>((v >> (8 * i)) & 0xffu));
        }
    };
    const auto data = static_cast<uint32_t>(samples.size() * 2);
    bytes += "RIFF";
    put(36 + data, 4);
    bytes += "WAVEfmt ";
    put(16, 4);
    put(1, 2); // PCM
    put(static_cast<uint32_t>(channels), 2);
    put(static_cast<uint32_t>(rate), 4);
    put(static_cast<uint32_t>(rate * channels * 2), 4);
    put(static_cast<uint32_t>(channels * 2), 2);
    put(16, 2);
    bytes += "data";
    put(data, 4);
    for (const int16_t s : samples) {
        put(static_cast<uint16_t>(s), 2);
    }
    std::ofstream out(file, std::ios::binary);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    return static_cast<bool>(out);
}

} // namespace

TEST_SUITE("game/music") {
TEST_CASE("each track is a loop of 16 to 32 whole bars of 4/4 at its tempo")
{
    for (const MusicTrack t : kTracks) {
        CAPTURE(static_cast<int>(t));
        const MusicBuffer& b = track(t);
        CHECK(b.bars >= 16);
        CHECK(b.bars <= 32);
        REQUIRE(b.bpm >= 70);
        CHECK(b.bpm <= 180);
        CHECK(b.stereo.size() == 2 * framesFor(b, kRate));
    }
}

TEST_CASE("each track sounds in both channels with a stereo image, peaks at most at 90%, and all sit at a like "
          "loudness")
{
    double quietest = 1.0, loudest = 0.0;
    for (const MusicTrack t : kTracks) {
        CAPTURE(static_cast<int>(t));
        const MusicBuffer& b = track(t);
        const std::vector<int16_t> left = channel(b, 0), right = channel(b, 1);
        int peak = 0;
        for (const int16_t s : b.stereo) {
            peak = std::max(peak, std::abs(static_cast<int>(s)));
        }
        CHECK(peak <= 32767 * 9 / 10);
        CHECK(rmsOf(left) > 0.03);
        CHECK(rmsOf(right) > 0.03);
        CHECK(left != right);
        quietest = std::min({quietest, rmsOf(left), rmsOf(right)});
        loudest = std::max({loudest, rmsOf(left), rmsOf(right)});
    }
    CHECK(loudest <= 2.0 * quietest); // no jump in level at a crossfade
}

TEST_CASE("each track joins its ends smoothly: in each channel the step from the last frame to the first is no larger "
          "than 99% of the steps inside")
{
    for (const MusicTrack t : kTracks) {
        for (size_t c = 0; c < 2; ++c) {
            CAPTURE(static_cast<int>(t));
            CAPTURE(c);
            const std::vector<int16_t> s = channel(track(t), c);
            REQUIRE(s.size() > 1);
            std::vector<int> steps;
            for (size_t i = 1; i < s.size(); ++i) {
                steps.push_back(std::abs(s[i] - s[i - 1]));
            }
            const auto p99 = steps.begin() + static_cast<std::ptrdiff_t>(steps.size() * 99 / 100);
            std::nth_element(steps.begin(), p99, steps.end());
            CHECK(std::abs(s.front() - s.back()) <= *p99);
        }
    }
}

TEST_CASE("composeTrack is pure, and the rate sets the length but never the tempo or the bars")
{
    for (const MusicTrack t : kTracks) {
        CAPTURE(static_cast<int>(t));
        const MusicBuffer once = composeTrack(t, 11025);
        const MusicBuffer twice = composeTrack(t, 11025);
        CHECK(once.stereo == twice.stereo);
        CHECK(once.bpm == track(t).bpm);
        CHECK(once.bars == track(t).bars);
        CHECK(once.stereo.size() == 2 * framesFor(once, 11025));
    }
    CHECK(composeTrack(MusicTrack::Count, kRate).stereo.empty());
    CHECK(composeTrack(MusicTrack::Menu, 0).stereo.empty());
}

TEST_CASE("the menu is calmer than the arenas, and the tracks all differ")
{
    for (const MusicTrack t : kTracks) {
        CAPTURE(static_cast<int>(t));
        if (t != MusicTrack::Menu) {
            CHECK(track(MusicTrack::Menu).bpm < track(t).bpm);
        }
        for (const MusicTrack u : kTracks) {
            if (u != t) {
                CHECK(track(t).stereo != track(u).stereo);
            }
        }
    }
}

TEST_CASE("v1.1 P0-2: each arena's own track; Lava Isle's is its own, in a tempo of its own, not Proving Grounds'")
{
    using kr::sim::ArenaId;
    CHECK(kr::game::arenaTrack(ArenaId::ProvingGrounds) == MusicTrack::Arena1); // D7: as before
    CHECK(kr::game::arenaTrack(ArenaId::SkyDocks) == MusicTrack::Arena2);
    CHECK(kr::game::arenaTrack(ArenaId::LavaIsle) == MusicTrack::Arena3);
    CHECK(kr::game::arenaTrack(ArenaId::LockYard) == MusicTrack::Arena1); // v1.2: an existing track
    const MusicBuffer& isle = track(kr::game::arenaTrack(ArenaId::LavaIsle));
    for (const ArenaId other : {ArenaId::ProvingGrounds, ArenaId::SkyDocks}) {
        CAPTURE(static_cast<int>(other));
        CHECK(isle.stereo != track(kr::game::arenaTrack(other)).stereo);
        CHECK(isle.bpm != track(kr::game::arenaTrack(other)).bpm);
    }
    CHECK(kr::game::arenaTrack(static_cast<ArenaId>(200)) == MusicTrack::Arena1); // any other arena
}

TEST_CASE("v1.1 P0-3: the final minute's track is faster than every arena's, so the change is heard")
{
    for (int id = 0; id < kr::sim::kArenaCount; ++id) {
        CAPTURE(id);
        CHECK(track(MusicTrack::FinalMinute).bpm > track(kr::game::arenaTrack(static_cast<kr::sim::ArenaId>(id))).bpm);
    }
}

TEST_CASE("with KR_DUMP_AUDIO=DIR set, every effect, the engine loop and every track are written to DIR as WAV files")
{
    const char* const dir = std::getenv("KR_DUMP_AUDIO");
    if (dir == nullptr || *dir == '\0') {
        return; // the usual run: nothing to write
    }
    const std::filesystem::path out(dir);
    std::filesystem::create_directories(out);
    constexpr std::array<const char*, kr::game::kSfxCount> sfxNames{
        "RocketLaunch", "Explosion", "MineDrop",    "MineBlast",    "StingerRound", "Pickup",     "SpikeOn",
        "Hit",          "Wreck",     "Respawn",     "MatchEnd",     "ShellLob",     "ShellBlast", "FrostShot",
        "Freeze",       "Shatter",   "OverdriveOn", "SentryDeploy", "SentryRound",  "PadLaunch",  "Teleport",
        "LavaHiss",     "UiMove",    "UiSelect",    "UiBack"};
    for (size_t i = 0; i < sfxNames.size(); ++i) {
        const auto id = static_cast<kr::game::SfxId>(i);
        const std::string name = (i < 10 ? "sfx-0" : "sfx-") + std::to_string(i) + "-" + sfxNames[i] + ".wav";
        CHECK(writeWav(out / name, kr::game::synth(id, kRate), 1, kRate));
    }
    const std::vector<int16_t> loop = kr::game::synthEngineLoop(kRate);
    std::vector<int16_t> engine; // looped 8 times, to hear the seam
    for (int i = 0; i < 8; ++i) {
        engine.insert(engine.end(), loop.begin(), loop.end());
    }
    CHECK(writeWav(out / "engine-loop-x8.wav", engine, 1, kRate));
    const std::array<const char*, kTracks.size()> names{"music-menu.wav", "music-arena1.wav", "music-arena2.wav",
                                                        "music-arena3-lava-isle.wav", "music-final-minute.wav"};
    for (size_t i = 0; i < kTracks.size(); ++i) {
        CHECK(writeWav(out / names[i], track(kTracks[i]).stereo, 2, kRate));
    }
    MESSAGE("wrote the audio to " << out.string());
}
} // TEST_SUITE("game/music")
