// Copyright (C) 2005 Dave Griffiths
//
// This program is free software; you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation; either version 2 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program; if not, write to the Free Software
// Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA 02111-1307, USA.

#include <config.h>
#ifdef WITH_AUDIO
#include <algorithm>
#include <cstring>
#include <cmath>
#include <stdexcept>
#include <audio_collector.h>
#include <audio_pipewire.h>
#include <logging.h>

static const int XRanges[NUM_BARS + 1] = {
  0, 1, 2, 3, 5, 7, 10, 14, 20, 28, 40, 54, 74, 101, 137, 187, 255
};

static float window_seconds(int length, unsigned int rate)
{
  if (!rate)
    throw std::invalid_argument("sample rate must be positive");
  return length / static_cast<float>(rate);
}

struct AudioCollector::BeatAnalysis {
  BeatSnapshot state;
  std::unique_ptr<BeatProcessor> processor;
  std::array<BeatEvent, 64> events;
  unsigned head = 0, count = 0, captureGeneration = 0;
  uint64_t discardedFrames = 0;
  bool live = false;
  bool observing = false, havePoint = false;
  BeatObservation latest;
  std::array<BeatObservation, 128> history;
  unsigned oldest = 0, retained = 0;
  BeatProcessor::Tempo setting;
  std::vector<BeatProcessor::Tempo> controls;

  void attach_observer() {
    processor->observe([this](const BeatProcessor::Tick &tick) {
      latest.update(tick);
      havePoint = true;
      if (!latest.notifications()) return;
      if (retained == history.size()) {
        oldest = (oldest + 1) % history.size();
        --retained;
      }
      history[(oldest + retained++) % history.size()] = latest;
    });
  }

  void reset(bool isLive, unsigned generation, BeatStatus status) {
    live = isLive;
    captureGeneration = generation;
    processor.reset();
    ++state.generation;
    state.status = status;
    state.last.reset();
    state.rate = 0;
    state.frame = 0;
    state.droppedEvents += count;
    head = count = 0;
    oldest = retained = 0;
    havePoint = false;
  }

  void process(std::span<const float> pcm, uint64_t first, unsigned rate,
               bool isLive, unsigned generation) {
    if (live != isLive || captureGeneration != generation ||
        (processor && (state.frame != first || state.rate != rate)))
      reset(isLive, generation, BeatStatus::Warming);
    if (!processor) {
      state.status = BeatStatus::Warming;
      if (!BeatProcessor::supportsRate(rate)) return;
      processor = std::make_unique<BeatProcessor>(rate, first);
      processor->applyTempo(setting);
      if (observing) attach_observer();
    }
    for (auto control : controls) {
      processor->applyTempo(control);
      setting = control;
    }
    controls.clear();
    processor->process(pcm, [&](const BeatProcessor::Beat &beat) {
      if (count == events.size()) {
        head = (head + 1) % events.size();
        --count;
        ++state.droppedEvents;
      }
      events[(head + count++) % events.size()] = {beat, rate, state.generation, ++state.eventCount};
    });
    state.frame = first + pcm.size(); // exclusive input cursor
    state.rate = rate;
    state.last = processor->trackedBeat();
    state.status = state.last ? BeatStatus::Tracking : BeatStatus::Warming;
  }
};

AudioCollector::AudioCollector(int length, unsigned int rate, PipeWireClient *device, int)
  : samplerate(rate), buffersize(length), attached(device && device->IsAttached()), Device(device),
    m_SubmitRate(rate), m_Session(attached ? device->Session() : 0),
    m_BufferTime(window_seconds(length, rate)), m_FFT(length),
    m_Pending(length), m_Buffer(length), m_WorkSamples(length), m_AudioBuffer(length), m_FFTBuffer(m_FFT.bins())
{
  m_Capture = std::make_shared<AudioCapture>(length);
  if (attached && device->m_SampleRate.load()) {
    samplerate = device->m_SampleRate.load();
    m_BufferTime = window_seconds(length, samplerate);
  }
}

AudioCollector::AudioCollector(char *port, int length, unsigned int rate, int fft_buffers)
  : AudioCollector(length, rate, PipeWireClient::Get(), fft_buffers)
{
  if (!attached) {
    attached = Device->Attach("freej");
    m_OwnsConnection = attached;
  }
  if (attached) {
    m_Session = Device->Session();
    if (Device->m_SampleRate.load()) {
      samplerate = Device->m_SampleRate.load();
      m_BufferTime = window_seconds(length, samplerate);
    }
    m_InputPort = AddAnalysisInput();
    if (m_InputPort >= 0) {
      Device->ConnectInput(m_InputPort, port);
    } else {
      if (m_OwnsConnection) Device->Detach();
      attached = false;
      error("Could not register PipeWire analysis input");
    }
  }
}

AudioCollector::~AudioCollector()
{
  if (m_Worker.joinable()) {
    m_Stop = true;
    m_Capture->wake();
    m_Worker.join();
  }
  if (!attached || !Device || m_Session != Device->Session()) return;
  if (m_OwnsConnection)
    Device->Detach();
  else if (m_InputPort >= 0)
    Device->RemoveInputPort(m_InputPort);
}

bool AudioCollector::IsConnected()
{
  return attached && Device->IsAttached() && Device->Session() == m_Session;
}

int AudioCollector::AddAnalysisInput()
{
  if (!IsConnected() || m_InputPort >= 0) return m_InputPort;
  if (!m_Capture->enable_wakeup()) return -1;
  try {
    m_Worker = std::thread(&AudioCollector::analysis_loop, this);
  } catch (const std::system_error &) {
    return -1;
  }
  m_InputPort = Device->AddInputPort(m_Capture);
  if (m_InputPort < 0) {
    m_Stop = true;
    m_Capture->wake();
    m_Worker.join();
    m_Stop = false;
  }
  return m_InputPort;
}

void AudioCollector::SubmitSamples(const float *samples, size_t count)
{
  std::lock_guard<std::mutex> analysis(m_AnalysisMutex);
  if (count && m_Beats && m_Beats->state.status != BeatStatus::Disabled)
    m_Beats->process({samples, count}, m_SubmitFrame, m_SubmitRate, false, 0);
  m_SubmitFrame += count;
  while (count) {
    const size_t n = std::min(count, m_Pending.size() - m_PendingSize);
    std::copy_n(samples, n, m_Pending.begin() + m_PendingSize);
    samples += n;
    count -= n;
    m_PendingSize += n;
    if (m_PendingSize == m_Pending.size()) {
      Bands power;
      analyze(m_Pending.data(), power);
      std::lock_guard<std::mutex> lock(m_Mutex);
      m_Pending.swap(m_Buffer);
      m_LatestPower = power;
      m_LatestPosition.generation = m_Capture->generation();
      m_LatestLive = false;
      m_PendingSize = 0;
    }
  }
}

void AudioCollector::analysis_loop()
{
  while (m_Capture->wait() && !m_Stop.load()) {
    AudioCapture::Position position;
    Bands power;
    {
      std::lock_guard<std::mutex> analysis(m_AnalysisMutex);
      consume_beat_capture();
      if (!m_Capture->read(m_WorkSamples.data(), position)) continue;
      analyze(m_WorkSamples.data(), power);
    }
    std::lock_guard<std::mutex> lock(m_Mutex);
    m_WorkSamples.swap(m_Buffer);
    m_LatestPower = power;
    m_LatestPosition = position;
    m_LatestLive = true;
  }
}

bool AudioCollector::SetBeatTracking(bool enabled)
{
  if (enabled && IsConnected() && AddAnalysisInput() < 0) return false;
  std::lock_guard<std::mutex> lock(m_AnalysisMutex);
  if (bool(m_Capture->beat_ticket() & 1) == enabled) return true;
  auto fresh = m_Beats ? nullptr : std::make_unique<BeatAnalysis>();
  m_Capture->set_beats(enabled);
  if (fresh) m_Beats = std::move(fresh);
  const auto status = Device ? BeatStatus::Disconnected : BeatStatus::Warming;
  m_Beats->reset(Device != nullptr, m_Capture->beat_queue().generation(),
                 enabled ? status : BeatStatus::Disabled);
  return true;
}

void AudioCollector::refresh_beat_connection()
{
  auto &b = *m_Beats;
  auto &queue = m_Capture->beat_queue();
  b.state.droppedInputFrames = queue.droppedFrames() + b.discardedFrames;
  if (!b.live || b.state.status == BeatStatus::Disabled) return;
  const unsigned generation = queue.generation();
  const bool connected = Device && PipeWireClient::m_Attached.load() &&
                         Device->Session() == m_Session && (generation & 1);
  if (generation != b.captureGeneration || (!connected && b.state.status != BeatStatus::Disconnected))
    b.reset(true, generation, connected ? BeatStatus::Warming : BeatStatus::Disconnected);
}

void AudioCollector::consume_beat_capture()
{
  if (!m_Beats) return;
  const unsigned ticket = m_Capture->beat_ticket();
  auto &queue = m_Capture->beat_queue();
  for (unsigned i = 0; i < BeatCaptureQueue::capacity; ++i) {
    const auto *block = queue.front();
    if (!block) break;
    if (block->ticket == ticket && block->generation == queue.generation() &&
        Device && PipeWireClient::m_Attached.load() && Device->Session() == m_Session) {
      try {
        m_Beats->process({block->pcm.data(), block->count}, block->first, block->rate,
                         true, block->generation);
      } catch (const std::exception &failure) {
        // Keep the legacy worker alive if analysis setup or conversion fails.
        m_Capture->set_beats(false);
        m_Beats->reset(true, queue.generation(), BeatStatus::Disabled);
        queue.pop();
        error("Stopping beat analysis: %s", failure.what());
        return;
      }
    } else if (block->ticket == ticket) {
      m_Beats->discardedFrames += block->count;
    }
    queue.pop();
  }
  refresh_beat_connection();
}

AudioCollector::BeatSnapshot AudioCollector::GetBeatState()
{
  std::lock_guard<std::mutex> lock(m_AnalysisMutex);
  if (!m_Beats) return {};
  refresh_beat_connection();
  return m_Beats->state;
}

std::vector<AudioCollector::BeatEvent> AudioCollector::DrainBeatEvents()
{
  std::lock_guard<std::mutex> lock(m_AnalysisMutex);
  std::vector<BeatEvent> result;
  if (!m_Beats) return result;
  refresh_beat_connection();
  auto &b = *m_Beats;
  result.reserve(b.count);
  for (unsigned i = 0; i < b.count; ++i)
    result.push_back(b.events[(b.head + i) % b.events.size()]);
  b.head = b.count = 0;
  return result;
}

bool AudioCollector::EnableBeatObservations() {
  if (!SetBeatTracking(true)) return false;
  std::lock_guard lock(m_AnalysisMutex);
  if (!m_Beats->observing) {
    m_Beats->observing = true;
    if (m_Beats->processor) m_Beats->attach_observer();
  }
  return true;
}

bool AudioCollector::QueueBeatTempo(BeatProcessor::Tempo tempo) {
  if (tempo.mode != BeatProcessor::TempoMode::Free) tempo.bpm = BeatProcessor::foldTempo(tempo.bpm);
  std::lock_guard lock(m_AnalysisMutex);
  if (!m_Beats || !m_Beats->observing || m_Beats->controls.size() == 64) return false;
  m_Beats->controls.push_back(tempo);
  return true;
}

AudioCollector::Observations AudioCollector::ReadBeatObservations(std::optional<uint64_t> after) {
  std::lock_guard lock(m_AnalysisMutex);
  Observations out;
  if (!m_Beats) return out;
  refresh_beat_connection();
  const auto &b = *m_Beats;
  out.clock = b.state;
  out.eventCount = b.latest.eventCount;
  out.beatCount = b.latest.beatCount;
  if (b.havePoint) out.latest = b.latest;
  if (after) {
    for (unsigned i = 0; i < b.retained; ++i) {
      const auto &point = b.history[(b.oldest + i) % b.history.size()];
      if (point.eventCount > *after) out.events.push_back(point);
    }
  }
  return out;
}

void AudioCollector::analyze(float *samples, Bands &power)
{
  m_FFT.Impulse2Freq(samples, m_FFTBuffer.data());
  for (int band = 0; band < NUM_BARS; ++band) {
    float sum = 0;
    const int end = std::min(XRanges[band + 1], m_FFT.bins());
    for (int bin = XRanges[band]; bin < end; ++bin) sum += m_FFTBuffer[bin];
    power[band] = sum * sum;
  }
}

float AudioCollector::GetHarmonic(int h)
{
  const int index = h % NUM_BARS;
  return m_FFTOutput[index < 0 ? index + NUM_BARS : index];
}

float *AudioCollector::GetFFT()
{
  const bool connected = IsConnected();
  const auto generation = m_Capture->generation();
  if (generation != m_Position.generation || (m_HasCapture && !connected)) {
    std::fill_n(m_FFTOutput, NUM_BARS, 0.f);
    m_Power.fill(0);
    std::fill(m_AudioBuffer.begin(), m_AudioBuffer.end(), 0.f);
    m_HasCapture = false;
    m_Position.generation = generation;
  }
  {
    std::unique_lock<std::mutex> lock(m_Mutex, std::try_to_lock);
    if (lock && m_LatestPosition.generation == generation && (!m_LatestLive || connected)) {
      m_Power = m_LatestPower;
      m_Position = m_LatestPosition;
      m_HasCapture = m_LatestLive;
      std::copy(m_Buffer.begin(), m_Buffer.end(), m_AudioBuffer.begin());
      if (m_HasCapture) {
        samplerate = m_Position.rate;
        m_BufferTime = window_seconds(buffersize, samplerate);
      }
    }
  }
  for (int band = 0; band < NUM_BARS; ++band) {
    float value = m_Power[band];
    value *= m_Gain * 0.025;
    m_FFTOutput[band] = ((m_FFTOutput[band] * m_SmoothingBias) +
                         value * (1 / m_SmoothingBias)) / 2.0f;
  }
  return m_FFTOutput;
}

void AudioCollector::get_audio(void *dest)
{
  const bool connected = IsConnected();
  std::unique_lock<std::mutex> lock(m_Mutex, std::try_to_lock);
  if (lock) {
    if (m_LatestLive && (!connected || m_LatestPosition.generation != m_Capture->generation()))
      std::memset(dest, 0, m_Buffer.size() * sizeof(float));
    else
      std::memcpy(dest, m_Buffer.data(), m_Buffer.size() * sizeof(float));
  }
}

#endif
