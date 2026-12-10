#include "BTrack.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <optional>
#include <span>
#include <stdexcept>
#include <vector>

namespace {
constexpr int sampleRate = 44100;
constexpr int hopSize = 512;
constexpr int activeSeconds = 24;
constexpr int silenceSeconds = 8;
constexpr double toleranceMs = 60.0;
constexpr std::array pulse{1.0, -0.75, 0.5, -0.25};

struct Hop {
    std::array<double, hopSize> pcm{};
    double odf = 0.0;
};

struct Observation {
    bool beat;
    double bpm;
    double score;
    bool operator==(const Observation&) const = default;
};

enum class Input { pcm, odf };

void require(bool condition, const char* message)
{
    if (!condition)
        throw std::runtime_error(message);
}

int hopsForSeconds(int seconds)
{
    return seconds * sampleRate / hopSize;
}

std::vector<int> clickSamples(int bpm, int startSeconds)
{
    std::vector<int> clicks;
    for (int i = 0; i < activeSeconds * bpm / 60; ++i) {
        const int offset = static_cast<int>(std::lround(i * 60.0 * sampleRate / bpm));
        clicks.push_back(startSeconds * sampleRate + 137 + offset);
    }
    return clicks;
}

std::vector<Hop> makeHops(int seconds, std::span<const int> clicks)
{
    std::vector<Hop> hops(hopsForSeconds(seconds));
    for (int sample : clicks) {
        hops.at(sample / hopSize).odf = 1.0;
        for (double value : pulse) {
            hops.at(sample / hopSize).pcm[sample % hopSize] = value;
            ++sample;
        }
    }
    return hops;
}

Observation step(BTrack& tracker, Hop hop, Input input)
{
    if (input == Input::pcm)
        tracker.processAudioFrame(hop.pcm.data());
    else
        tracker.processOnsetDetectionFunctionSample(hop.odf);
    Observation observation{tracker.beatDueInCurrentFrame(), tracker.getCurrentTempoEstimate(),
                            tracker.getLatestCumulativeScoreValue()};
    require(std::isfinite(observation.bpm) && observation.bpm > 0.0 &&
                std::isfinite(observation.score) && observation.score >= 0.0,
            "BTrack returned an invalid tempo or score");
    return observation;
}

std::vector<Observation> trace(std::span<const Hop> hops, Input input)
{
    BTrack tracker;
    std::vector<Observation> observations;
    for (const Hop& hop : hops)
        observations.push_back(step(tracker, hop, input));
    return observations;
}

struct Alignment {
    int predicted = 0;
    int aligned = 0;
    int clicks = 0;
    double maxErrorMs = 0.0;
    std::optional<double> acquiredSeconds;
};

Alignment compareClicks(std::span<const Observation> observations, std::span<const int> clicks,
                        int bpm, int startSeconds)
{
    Alignment result;
    // Measure against source sample positions at hop completion. The upstream
    // frame-index helper maps the same index to the start of the hop.
    const int steadyStart = (startSeconds + 8) * sampleRate;
    const int end = (startSeconds + activeSeconds) * sampleRate;
    result.clicks = static_cast<int>(std::count_if(clicks.begin(), clicks.end(),
                                                   [=](int click) { return click >= steadyStart; }));
    int previousClick = -1;
    int consecutive = 0;
    int lastSteadyClick = -1;
    for (int i = hopsForSeconds(startSeconds); i < hopsForSeconds(startSeconds + activeSeconds); ++i) {
        if (!observations[i].beat)
            continue;
        const int sample = (i + 1) * hopSize;
        const auto nearest = std::min_element(clicks.begin(), clicks.end(), [=](int a, int b) {
            return std::abs(a - sample) < std::abs(b - sample);
        });
        const int index = static_cast<int>(nearest - clicks.begin());
        const double errorMs = std::abs(*nearest - sample) * 1000.0 / sampleRate;
        const bool aligned = errorMs <= toleranceMs && std::abs(observations[i].bpm - bpm) <= 3.0;
        consecutive = aligned ? (consecutive > 0 && index == previousClick + 1 ? consecutive + 1 : 1) : 0;
        previousClick = index;
        if (consecutive == 4 && !result.acquiredSeconds)
            result.acquiredSeconds = static_cast<double>(sample) / sampleRate - startSeconds;
        if (sample >= steadyStart && sample < end) {
            ++result.predicted;
            result.maxErrorMs = std::max(result.maxErrorMs, errorMs);
            if (aligned && *nearest >= steadyStart && index != lastSteadyClick) {
                ++result.aligned;
                lastSteadyClick = index;
            }
        }
    }
    return result;
}

int beatCount(std::span<const Observation> observations)
{
    return static_cast<int>(std::count_if(observations.begin(), observations.end(),
                                          [](const Observation& hop) { return hop.beat; }));
}

void checkAlignment(std::span<const Observation> observations, std::span<const int> clicks,
                    int bpm, int startSeconds)
{
    const Alignment measured = compareClicks(observations, clicks, bpm, startSeconds);
    const Observation& last = observations[hopsForSeconds(startSeconds + activeSeconds) - 1];
    std::cout << "clicks bpm=" << bpm << " start_s=" << startSeconds
              << " tempo_bpm=" << last.bpm << " end_score=" << last.score
              << " acquired_s=" << measured.acquiredSeconds.value_or(-1.0)
              << " steady_clicks=" << measured.clicks << " predicted=" << measured.predicted
              << " aligned=" << measured.aligned << " max_error_ms=" << measured.maxErrorMs << '\n';
    require(measured.acquiredSeconds.has_value(), "four consecutive aligned beats were never acquired");
    require(measured.aligned >= 0.9 * measured.clicks && measured.aligned >= 0.9 * measured.predicted,
            "steady-state alignment fell below 90% within 60 ms and 3 BPM");
}

void checkInputs(Input input)
{
    std::cout << (input == Input::pcm ? "PCM" : "ODF") << '\n';
    const auto quiet = trace(makeHops(activeSeconds, {}), input);
    require(beatCount(quiet) > 0 && quiet.back().score > 0.0, "upstream silence prediction changed");
    const auto first = std::find_if(quiet.begin(), quiet.end(), [](const Observation& hop) { return hop.beat; });
    std::cout << "silence beats=" << beatCount(quiet) << " first_prediction_s="
              << BTrack::getBeatTimeInSeconds(first - quiet.begin() + 1, hopSize, sampleRate)
              << " end_score=" << quiet.back().score << " end_bpm=" << quiet.back().bpm << '\n';

    for (int bpm : {90, 120, 150}) {
        const auto firstClicks = clickSamples(bpm, 0);
        auto clicks = firstClicks;
        const bool restart = bpm == 120;
        const int restartSeconds = activeSeconds + silenceSeconds;
        const auto rest = restart ? clickSamples(bpm, restartSeconds) : std::vector<int>{};
        clicks.insert(clicks.end(), rest.begin(), rest.end());
        const auto hops = makeHops(restart ? restartSeconds + activeSeconds : activeSeconds, clicks);
        const auto observations = trace(hops, input);
        require(observations == trace(hops, input), "repeated hop traces diverged");
        checkAlignment(observations, firstClicks, bpm, 0);
        if (restart) {
            const auto gap = std::span(observations).subspan(hopsForSeconds(activeSeconds) + 1,
                                                             hopsForSeconds(silenceSeconds) - 1);
            require(beatCount(gap) > 0, "upstream did not predict any beats while input stopped");
            std::cout << "stopped beats=" << beatCount(gap) << " end_score=" << gap.back().score
                      << " end_bpm=" << gap.back().bpm << '\n';
            checkAlignment(observations, rest, bpm, restartSeconds);
        }
    }
}

void checkIndependentInstances()
{
    const auto hopsA = makeHops(activeSeconds, clickSamples(90, 0));
    const auto hopsB = makeHops(activeSeconds, clickSamples(150, 0));
    const auto expectedA = trace(hopsA, Input::pcm);
    const auto expectedB = trace(hopsB, Input::odf);
    require(expectedA != expectedB, "instance inputs did not produce different traces");

    BTrack first;
    std::size_t i = 0;
    {
        BTrack second;
        for (; i < hopsA.size() / 2; ++i) {
            require(step(first, hopsA[i], Input::pcm) == expectedA[i], "second instance disturbed the first");
            require(step(second, hopsB[i], Input::odf) == expectedB[i], "first instance disturbed the second");
        }
    }
    for (; i < hopsA.size(); ++i)
        require(step(first, hopsA[i], Input::pcm) == expectedA[i], "destroying the second instance disturbed the first");
    std::cout << "independent interleaved instances matched isolated traces through destruction\n";
}

void checkTempoControls()
{
    BTrack hinted;
    require(hinted.getHopSize() == hopSize && !hinted.beatDueInCurrentFrame() &&
                hinted.getCurrentTempoEstimate() == 120.0 && hinted.getLatestCumulativeScoreValue() == 0.0,
            "upstream initial state changed");
    const double hopSeconds = static_cast<double>(hopSize) / sampleRate;
    require(std::abs(BTrack::getBeatTimeInSeconds(7, hopSize, sampleRate) - 7 * hopSeconds) < 1e-12,
            "upstream beat-time units changed");
    std::cout << "startup bpm=120 beat=0 score=0 hop_ms=" << hopSeconds * 1000.0 << '\n';

    BTrack lowerHint;
    BTrack upperHint;
    hinted.setTempo(90.0);
    lowerHint.setTempo(45.0);
    upperHint.setTempo(180.0);
    require(hinted.getLatestCumulativeScoreValue() == 150.0 &&
                hinted.getCurrentTempoEstimate() == 120.0 && !hinted.beatDueInCurrentFrame(),
            "tempo hint did not seed history while preserving the prior estimate and beat flag");
    std::cout << "hint=90 (also 45, 180) immediate_bpm=" << hinted.getCurrentTempoEstimate()
              << " seeded_score=" << hinted.getLatestCumulativeScoreValue() << '\n';

    BTrack fixed;
    BTrack lowerFixed;
    BTrack upperFixed;
    fixed.fixTempo(90.0);
    lowerFixed.fixTempo(45.0);
    upperFixed.fixTempo(180.0);
    const auto hops = makeHops(activeSeconds, clickSamples(120, 0));
    Observation beforeUnlock{};
    Observation afterUnlock{};
    for (const Hop& hop : hops) {
        const auto value = step(hinted, hop, Input::odf);
        require(value == step(lowerHint, hop, Input::odf) && value == step(upperHint, hop, Input::odf),
                "tempo hint octave folding changed");
        beforeUnlock = step(fixed, hop, Input::odf);
        require(beforeUnlock == step(lowerFixed, hop, Input::odf) &&
                    beforeUnlock == step(upperFixed, hop, Input::odf),
                "tempo lock octave folding changed");
    }
    fixed.doNotFixTempo();
    for (const Hop& hop : hops)
        afterUnlock = step(fixed, hop, Input::odf);
    std::cout << "lock=90 input_bpm=120 before_unlock_bpm=" << beforeUnlock.bpm
              << " after_unlock_bpm=" << afterUnlock.bpm << '\n';
    require(beforeUnlock.bpm < 100.0, "locked tracker followed the 120 BPM input");
    require(std::abs(afterUnlock.bpm - 120.0) <= 3.0, "tempo unlock did not return to 120 BPM input");
}
}  // namespace

int main()
{
    try {
        checkTempoControls();
        checkInputs(Input::pcm);
        checkInputs(Input::odf);
        checkIndependentInstances();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
