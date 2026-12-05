#include "playback.h"
#include "../editor/render.h"
#include <context.h>
#include <jsparser.h>
#include "../script_thread.h"

namespace freej_engine {
SchedulerMode parse_scheduler(const std::string &name) {
  if (name=="live") return SchedulerMode::live;
  if (name=="timeline") return SchedulerMode::timeline;
  throw freej_edit::Error("invalid_request","/scheduler","expected live or timeline scheduler");
}
const char *scheduler_name(SchedulerMode mode) { return mode==SchedulerMode::live ? "live" : "timeline"; }
PlaybackSession::PlaybackSession(std::unique_ptr<Context> context,SchedulerMode mode,
    std::shared_ptr<const freej_edit::Project> project,std::vector<std::shared_ptr<CompositionSource>> sources)
  : context_(std::move(context)),mode_(mode),project_(std::move(project)) {
  if (!context_) throw std::invalid_argument("playback requires a context");
  if (mode_==SchedulerMode::timeline) {
    if (!project_) throw std::invalid_argument("timeline playback requires a file project");
    if (sources.empty()) sources.push_back(freej_edit::project_source(*project_));
    CompositionOptions options; options.workers=4;
    options.interrupted=[this] { return context_->quit.load(); };
    options.request_at=[this](auto n,const auto &r) { return project_->request(n,r.epoch); };
    CompositionView view{unsigned(project_->width),unsigned(project_->height),{}};
    for (std::size_t n=0;n<sources.size();++n) view.sources.push_back(n);
    clock_=std::make_unique<CompositionClock>(std::move(sources),std::vector<CompositionView>{view},options);
  } else if (project_ || !sources.empty()) throw std::invalid_argument("live playback uses native context layers");
}
PlaybackSession::~PlaybackSession() {
  if (clock_) clock_->cancel();
  last_.reset(); clock_.reset();
  // The owned Context now joins its live workers and releases controllers.
}
timeval PlaybackSession::step(const FrameHost &host) {
  auto &context=*context_;
  if (mode_==SchedulerMode::live) return step_frame(context,host);
  if (host.dispatch_input) host.dispatch_input();
  if (context.quit) return host.now();
  if (next_>=project_->output_count()) { context.quit=true; return host.now(); }
  // Scripts may deliver controllers, but independently paced layers cannot be
  // silently added to a timeline session's fixed contributor table.
  for (auto *screen=context.screens.begin();screen;screen=static_cast<ViewPort *>(screen->next))
    if (screen->layers.len()) throw freej_edit::Error("unavailable_capability","/scheduler",
        "timeline playback accepts the selected file project; additional live layers require live scheduler");
  if (!context.pause || !last_) { last_=clock_->evaluate(project_->request(next_)); ++next_; }
  for (auto *screen=context.screens.begin();screen;screen=static_cast<ViewPort *>(screen->next)) {
    if (screen->changeres) screen->handle_resize();
    present_composition(*screen,*last_,0);
    host.present(*screen);
  }
  if (context.js) { context.js->checkpoint(); context.js->gc(); }
  return host.now();
}
void PlaybackSession::cafudda() {
  auto &context=*context_;
  if (mode_==SchedulerMode::live) { context.cafudda(0.0); return; }
  if (context.js && !script_thread::servicing_host()) {
    script_thread::on_owner([&] { script_thread::on_host([&] { cafudda(); }); }); return;
  }
  FrameHost host{{},[](ViewPort &screen) { FrameAccess::capture(screen); screen.show(); },[] {
    timeval now; gettimeofday(&now,nullptr); return now;
  }};
  if (context.poll_events) {
    context.event.type=SDL_EVENT_FIRST;
    if (SDL_IsMainThread()) SDL_PumpEvents();
    host.dispatch_input=[&] { context.handle_controllers(); };
  }
  try { step(host); context.fps.calc(); }
  catch (const CompositionFailure &e) {
    if (e.code==CompositionError::cancelled && context.quit) return;
    throw;
  }
  context.fps.delay(); // Presentation pacing never selects or skips source time.
}
}
