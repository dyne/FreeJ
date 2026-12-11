#include <config.h>
#ifdef WITH_AUDIO
#include <audio_collector.h>
#include <jsparser.h>
#include <jsparser_data.h>
#include "editor/file_beats.h"
#include <algorithm>
#include <cmath>
#include <mozilla/ScopeExit.h>

DECLARE_CLASS("BeatSource", js_beat_source_class);

namespace {
using TempoMode = BeatProcessor::TempoMode;
using Status = AudioCollector::BeatStatus;
constexpr std::uint64_t maxSafeId = (std::uint64_t{1} << 53) - 1;

struct Reading {
  Status status = Status::Warming;
  unsigned rate = 0;
  std::uint64_t frame = 0, generation = 1, inputLoss = 0;
  std::uint64_t eventCount = 0, beatCount = 0;
  std::optional<double> dispatchTime;
  bool eof = false;
  std::optional<BeatProcessor::Tick> tick;
};

const char *name(Status status) {
  switch (status) {
    case Status::Tracking: return "tracking";
    case Status::Disabled: return "disabled";
    case Status::Disconnected: return "disconnected";
    default: return "warming";
  }
}
const char *name(BeatNotification kind) {
  switch (kind) {
    case BeatNotification::Beat: return "beat";
    case BeatNotification::Tempo: return "tempo";
    default: return "onset";
  }
}

bool validTempo(JS::Value value) {
  return value.isNumber() && std::isfinite(value.toNumber()) && value.toNumber() > 0;
}

bool safeUnsigned(JS::Value v) {
  return v.isNumber() && v.toNumber() >= 0 && v.toNumber() <= maxSafeId &&
         std::trunc(v.toNumber()) == v.toNumber();
}

// Numeric timestamps round-trip the exact double seconds we publish. Rational
// timestamps use integer arithmetic even when num * rate exceeds 53 bits.
bool fileFrame(JSContext *cx,const freej_edit::RecordedFileBeats &file,
               JS::HandleValue value,std::uint64_t &frame) {
  const auto end = std::uint64_t(file.frames);
  const unsigned rate = file.beats.rate;
  if (value.isNumber()) {
    const double seconds = value.toNumber();
    if (!std::isfinite(seconds) || seconds < 0) JS_ERROR("expected finite nonnegative seconds");
    if (seconds >= double(end)/rate) { frame = end; return true; }
    frame = std::uint64_t(seconds * rate);
    if (double(frame)/rate > seconds) --frame;
    else if (double(frame + 1)/rate <= seconds) ++frame;
    return true;
  }
  if (!value.isObject()) JS_ERROR("expected seconds or a rational {num,den}");
  JS::RootedObject obj(cx,&value.toObject());
  JS::RootedValue num(cx),den(cx);
  if (!JS_GetProperty(cx,obj,"num",&num) || !JS_GetProperty(cx,obj,"den",&den)) return false;
  if (!safeUnsigned(num) || !safeUnsigned(den) || den.toNumber() == 0)
    JS_ERROR("expected nonnegative safe integer numerator and positive safe integer denominator");
  auto scaled = __int128(std::uint64_t(num.toNumber())) * rate / std::uint64_t(den.toNumber());
  frame = std::uint64_t(std::min<__int128>(scaled,end));
  return true;
}

Reading liveReading(const AudioCollector::Observations &data) {
  Reading r;
  r.status = data.clock.status;
  r.rate = data.clock.rate;
  r.frame = data.clock.frame;
  r.generation = data.clock.generation;
  r.inputLoss = data.clock.droppedInputFrames;
  r.eventCount = data.eventCount;
  r.beatCount = data.beatCount;
  if (data.latest) r.tick = data.latest->tick;
  return r;
}
} // namespace

// All JS handles and dispatch cursors belong to one logical script execution.
class JsBeatSource {
public:
  JsBeatSource(JSContext *cx, JS::HandleObject obj, std::shared_ptr<AudioCollector> audio)
      : wrapper(cx,obj), live(std::move(audio)) {
    if (!live || !live->EnableBeatObservations()) throw std::runtime_error("cannot enable live beat analysis");
    cursor = live->ReadBeatObservations().eventCount;
  }
  JsBeatSource(JSContext *cx, JS::HandleObject obj, freej_edit::RecordedFileBeats index)
      : wrapper(cx,obj), file(std::move(index)) {
    cursor = fileReading(0).eventCount;
  }

  ~JsBeatSource() { js_set_private(wrapper,nullptr); }
  JS::PersistentRootedObject wrapper;
  std::shared_ptr<AudioCollector> live;
  std::optional<freej_edit::RecordedFileBeats> file;
  std::uint64_t position = 0;
  auto after(std::uint64_t frame) const {
    return std::upper_bound(file->points.begin(),file->points.end(),frame,
        [](auto sample,const BeatObservation &point) { return sample < point.tick.frame; });
  }
  Reading fileReading(std::uint64_t frame) const {
    Reading r;
    r.rate = file->beats.rate;
    r.frame = frame;
    r.eof = frame == std::uint64_t(file->frames);
    r.beatCount = file->beats.after({std::int64_t(frame),r.rate});
    const auto next = after(frame);
    if (next != file->points.begin()) {
      const auto &last = *std::prev(next);
      r.tick = last.tick;
      r.eventCount = last.eventCount;
      if (last.tick.tracked && !r.eof) r.status = Status::Tracking;
    }
    return r;
  }
  Reading current() const {
    return live ? liveReading(live->ReadBeatObservations()) : fileReading(position);
  }

  bool snapshot(JSContext *cx,const Reading &r,const char *kind,JS::MutableHandleValue output) const {
    JS::RootedObject object(cx,JS_NewPlainObject(cx));
    if (!object) return false;
    auto string = [&](const char *key,const char *value) {
      JS::RootedString s(cx,JS_NewStringCopyZ(cx,value));
      return s && JS_DefineProperty(cx,object,key,s,JSPROP_ENUMERATE);
    };
    auto number = [&](const char *key,std::optional<double> x) {
      JS::RootedValue value(cx,x ? JS::DoubleValue(*x) : JS::NullValue());
      return JS_DefineProperty(cx,object,key,value,JSPROP_ENUMERATE);
    };
    std::optional<double> time, bpm, last, interval, next, phase, flux, score;
    if (r.rate) time = double(r.frame)/r.rate;
    if (r.tick) {
      flux = r.tick->flux;
      score = r.tick->score;
      if (r.rate && r.tick->tracked && r.status == Status::Tracking) {
        const auto &beat = *r.tick->tracked;
        bpm = beat.bpm;
        last = double(beat.frame)/r.rate;
        interval = 60.0 / beat.bpm;
        const auto elapsed = (double(r.frame) - double(beat.frame))/r.rate;
        const auto periods = std::max(0.0,elapsed) / *interval;
        phase = periods - std::floor(periods);
        next = *last + (1 + std::floor(periods)) * *interval;
      }
    }
    if (!string("type",kind) || !string("status",r.eof ? "ended" : name(r.status)) ||
        !string("clock",live ? "capture" : "file") ||
        !number("generation",r.generation) || !number("eventCount",r.eventCount) ||
        !number("beatCount",r.beatCount) || !number("droppedInputFrames",r.inputLoss) ||
        !number("droppedEvents",lost) || !number("sampleRate",r.rate ? std::optional<double>(r.rate) : std::nullopt) ||
        !number("frame",r.rate ? std::optional<double>(r.frame) : std::nullopt) ||
        !number("time",time) || !number("dispatchTime",r.dispatchTime) ||
        !number("bpm",bpm) || !number("interval",interval) ||
        !number("lastBeat",last) || !number("nextBeat",next) || !number("phase",phase) ||
        !number("onsetStrength",flux) || !number("score",score)) return false;
    if (file && (!JS_DefineProperty(cx,object,"eof",r.eof ? JS::TrueHandleValue : JS::FalseHandleValue,JSPROP_ENUMERATE) ||
                 !number("duration",double(file->frames)/file->beats.rate) ||
                 !number("mediaOrigin",double(file->origin.num)/file->origin.den) ||
                 !string("indexKey",std::get<std::string>(file->beats.cache.at("key").value).c_str()))) return false;
    if (!JS_FreezeObject(cx,object)) return false;
    output.setObject(*object);
    return true;
  }

  struct Listener {
    BeatNotification kind;
    std::uint64_t after, binding;
    JS::PersistentRootedValue callback;
    Listener(JSContext *cx,JS::HandleValue fn,BeatNotification kind,std::uint64_t after)
      : kind(kind), after(after), binding(js_execution(cx)->next_beat_binding()), callback(cx,fn) {}
  };
  std::map<std::uint64_t,Listener> listeners;
  std::uint64_t nextId = 0, cursor = 0, lost = 0;
  JS::Value *dispatchState = nullptr; // points into a stack root for this callback
  bool emit(JSContext *cx,const Reading &r,BeatNotification kind) {
    auto active = [&] {
      return js_execution(cx)->accepts_beat_callbacks() &&
             (!live || live->GetBeatState().generation == r.generation);
    };
    if (!active()) return true;
    JS::RootedValue state(cx);
    if (!snapshot(cx,r,name(kind),&state)) return false;
    cursor = r.eventCount;
    auto restore = mozilla::MakeScopeExit([&] { dispatchState = nullptr; });
    dispatchState = state.address();
    const auto limit = nextId;
    std::uint64_t id = 0;
    while (true) {
      auto it = listeners.upper_bound(id);
      if (it == listeners.end() || it->first > limit) break;
      id = it->first;
      if (it->second.kind != kind || (live && it->second.after >= cursor)) continue;
      if (!active()) break;
      JS::RootedValue fn(cx,it->second.callback), result(cx);
      if (!JS::Call(cx,JS::UndefinedHandleValue,fn,JS::HandleValueArray(state),&result))
        js_report_exception(cx);
    }
    return true;
  }

  template<class Visit>
  static bool events(Reading &r,const BeatObservation &point,Visit visit) {
    r.frame = point.tick.frame;
    r.tick = point.tick;
    r.beatCount = point.beatCount;
    r.status = point.tick.tracked ? Status::Tracking : Status::Warming;
    bool ok = true;
    point.each([&](BeatNotification kind,std::uint64_t seq) {
      r.eventCount = seq;
      if (ok) ok = visit(kind);
    });
    return ok;
  }

  bool dispatch(JSContext *cx) {
    if (!live || dispatchState) return true;
    const auto data = live->ReadBeatObservations(cursor);
    Reading r = liveReading(data);
    if (r.rate) r.dispatchTime = double(r.frame)/r.rate;
    for (const auto &point : data.events) {
      const auto before = point.eventCount - point.notifications();
      if (cursor < before) { lost += before - cursor; cursor = before; }
      if (!events(r,point,[&](auto kind) { return r.eventCount <= cursor || emit(cx,r,kind); }))
        return false;
    }
    if (data.eventCount > cursor) { lost += data.eventCount-cursor; cursor=data.eventCount; }
    return true;
  }

  bool advance(JSContext *cx,std::uint64_t end) {
    if (end < position) JS_ERROR("use seek to move a file beat source backwards");
    if (listeners.empty()) {
      position = end;
      cursor = fileReading(end).eventCount;
      return true;
    }
    // Include the current hop on retry after a JS allocation failure. Cursor
    // excludes each notification which has already reached its listeners.
    auto it = position ? after(position - 1) : file->points.begin();
    Reading r;
    r.rate = file->beats.rate;
    for (const auto stop = after(end); it != stop; ++it) {
      if (!it->notifications() || it->eventCount <= cursor) continue;
      position = it->tick.frame;
      if (!events(r,*it,[&](auto kind) { return r.eventCount <= cursor || emit(cx,r,kind); }))
        return false;
    }
    position = end;
    return true;
  }

  bool between(JSContext *cx,std::uint64_t first,std::uint64_t end,JS::MutableHandleValue output) const {
    if (end < first) JS_ERROR("eventsBetween requires an increasing sample range");
    JS::RootedObject array(cx,JS::NewArrayObject(cx,0));
    if (!array) return false;
    Reading r;
    r.rate = file->beats.rate;
    std::uint32_t n = 0;
    for (auto it = after(first), stop = after(end); it != stop; ++it) {
      if (!it->notifications()) continue;
      if (!events(r,*it,[&](auto kind) {
        JS::RootedValue state(cx);
        return snapshot(cx,r,name(kind),&state) && JS_SetElement(cx,array,n++,state);
      })) return false;
    }
    output.setObject(*array);
    return true;
  }
};

void JsExecutionContext::own_beat_source(std::shared_ptr<JsBeatSource> source) {
  beat_sources_.push_back(source);
  if (source->live && !has_live_source_) {
    has_live_source_ = true;
    ++parser->live_beat_realms_;
  }
}

bool JsExecutionContext::accepts_beat_callbacks() const {
  return !retiring_ && parser->accepts_beat_callbacks();
}

void JsExecutionContext::pump_beats() {
  JsRealmScope realm(*this);
  const auto size = beat_sources_.size();
  for (std::size_t i = 0; i < size && accepts_beat_callbacks(); ++i) {
    auto source = beat_sources_[i];
    if (!source->live || source->listeners.empty()) continue;
    try {
      if (source->dispatch(cx)) continue;
    } catch (const std::bad_alloc &) {
      JS_ReportOutOfMemory(cx);
    }
    js_report_exception(cx);
  }
}

void JsExecutionContext::release_beat_listeners_after(std::uint64_t generation) {
  for (auto &source : beat_sources_)
    for (auto it = source->listeners.begin(); it != source->listeners.end();)
      if (it->second.binding > generation) it = source->listeners.erase(it);
      else ++it;
}

JS(js_beat_source_constructor) {
  JS_CHECK_ARGC(1);
  auto *execution = js_execution(cx);
  if (!execution) JS_ERROR("BeatSource needs an active script context");
  try {
    std::shared_ptr<JsBeatSource> source;
    if (auto *audio = static_cast<AudioCollector *>(js_get_native(cx,argv[0],&js_audio_jack_class))) {
      if (argc != 1) JS_ERROR("expected BeatSource(audioJack)");
      source = std::make_shared<JsBeatSource>(cx,obj,execution->owner_parser()->audio_collector(cx,audio));
    } else {
      if (argc < 2 || argc > 4 || !argv[0].isString() || !argv[1].isInt32() || argv[1].toInt32() < 0)
        JS_ERROR("expected BeatSource(path, stream[, tempo[, fixed]])");
      std::string path;
      if (!js_get_string(cx,argv[0],path)) return false;
      if (path.empty() || path.find('\0') != std::string::npos) JS_ERROR("expected nonempty local filename");
      BeatProcessor::Tempo tempo;
      if (argc >= 3) {
        if (!validTempo(argv[2]) || (argc == 4 && !argv[3].isBoolean()))
          JS_ERROR("expected positive finite tempo and optional boolean fixed flag");
        tempo = {(argc == 4 && argv[3].toBoolean()) ? TempoMode::Fixed : TempoMode::Hint,argv[2].toNumber()};
      }
      source = std::make_shared<JsBeatSource>(cx,obj,freej_edit::index_file_beats(path,argv[1].toInt32(),tempo));
    }
    execution->own_beat_source(source);
    js_set_private(obj,source.get());
    rval.setObject(*obj);
    return true;
  } catch (const std::bad_alloc &) { JS_ReportOutOfMemory(cx); }
    catch (const std::exception &e) { JS_ReportErrorUTF8(cx,"%s",e.what()); }
  return false;
}

namespace {
JsBeatSource &source(JSObject *obj) { return *static_cast<JsBeatSource *>(js_private(obj)); }
JS(state) {
  auto &s = source(obj);
  if (s.dispatchState) { rval.set(*s.dispatchState); return true; }
  return s.snapshot(cx,s.current(),"state",rval);
}
JS(dispatch) {
  try { return source(obj).dispatch(cx); }
  catch (const std::bad_alloc &) { JS_ReportOutOfMemory(cx); return false; }
}
JS(stateAt) {
  auto &s = source(obj);
  if (!s.file || argc != 1) JS_ERROR("stateAt requires a file source and one timestamp");
  std::uint64_t frame;
  return fileFrame(cx,*s.file,argv[0],frame) && s.snapshot(cx,s.fileReading(frame),"state",rval);
}
JS(eventsBetween) {
  auto &s = source(obj);
  if (!s.file || argc != 2) JS_ERROR("eventsBetween requires a file source and two timestamps");
  std::uint64_t first,end;
  return fileFrame(cx,*s.file,argv[0],first) && fileFrame(cx,*s.file,argv[1],end) &&
         s.between(cx,first,end,rval);
}
template<bool seek>
JS(moveFile) {
  auto &s = source(obj);
  if (!s.file || argc != 1) JS_ERROR("file transport requires a file source and one timestamp");
  if (s.dispatchState) JS_ERROR("cannot move this file transport from its own event callback");
  std::uint64_t frame;
  if (!fileFrame(cx,*s.file,argv[0],frame)) return false;
  if constexpr (seek) {
    s.position = frame;
    s.cursor = s.fileReading(frame).eventCount;
  } else if (!s.advance(cx,frame)) return false;
  return s.snapshot(cx,s.current(),"state",rval);
}
template<BeatNotification kind>
JS(subscribe) {
  if (argc != 1 || !argv[0].isObject() || !JS::IsCallable(&argv[0].toObject()))
    JS_ERROR("expected a callback function");
  auto &s = source(obj);
  if (s.nextId == maxSafeId) JS_ERROR("subscription ID space exhausted");
  try {
    auto id = ++s.nextId;
    // Live audio may already have arrived before registration. A file moves
    // only when the owner advances it and may replay earlier sequence IDs.
    const auto after = s.live ? s.current().eventCount : 0;
    s.listeners.try_emplace(id,cx,argv[0],kind,after);
    rval.setNumber(double(id));
    return true;
  } catch (const std::bad_alloc &) { JS_ReportOutOfMemory(cx); return false; }
}
JS(unsubscribe) {
  if (argc != 1 || !validTempo(argv[0]) || argv[0].toNumber() > maxSafeId ||
      std::trunc(argv[0].toNumber()) != argv[0].toNumber()) JS_ERROR("expected subscription ID");
  rval.setBoolean(source(obj).listeners.erase(std::uint64_t(argv[0].toNumber())) != 0);
  return true;
}
template<TempoMode mode>
JS(control) {
  auto &s = source(obj);
  if (!s.live) JS_ERROR("select file tempo at index preparation");
  BeatProcessor::Tempo tempo{mode,0};
  if constexpr (mode != TempoMode::Free) {
    if (argc != 1 || !validTempo(argv[0])) JS_ERROR("expected finite positive tempo");
    tempo.bpm = argv[0].toNumber();
  } else if (argc) JS_ERROR("releaseTempo takes no arguments");
  try {
    if (!s.live->QueueBeatTempo(tempo)) JS_ERROR("analysis tempo queue unavailable or full");
  } catch (const std::bad_alloc &) { JS_ReportOutOfMemory(cx); return false; }
  return true;
}
}

#define BEAT_METHOD(name,fn,n) JS_FN(name,(js_method<fn,&js_beat_source_class>),n,0)
JSFunctionSpec js_beat_source_methods[] = {
  BEAT_METHOD("getBeatState",state,0),
  BEAT_METHOD("stateAt",stateAt,1),
  BEAT_METHOD("eventsBetween",eventsBetween,2),
  BEAT_METHOD("advanceTo",moveFile<false>,1),
  BEAT_METHOD("seek",moveFile<true>,1),
  BEAT_METHOD("onBeat",subscribe<BeatNotification::Beat>,1),
  BEAT_METHOD("onOnset",subscribe<BeatNotification::Onset>,1),
  BEAT_METHOD("onTempoChange",subscribe<BeatNotification::Tempo>,1),
  BEAT_METHOD("unsubscribe",unsubscribe,1),
  BEAT_METHOD("setTempo",control<TempoMode::Hint>,1),
  BEAT_METHOD("fixTempo",control<TempoMode::Fixed>,1),
  BEAT_METHOD("releaseTempo",control<TempoMode::Free>,0),
  BEAT_METHOD("dispatch",dispatch,0),
  JS_FS_END
};
#endif
