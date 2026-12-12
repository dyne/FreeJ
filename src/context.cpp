/*  FreeJ
 *  (c) Copyright 2001 - 2007 Denis Roio <jaromil@dyne.org>
 *
 * This source code is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Public License as published 
 * by the Free Software Foundation; either version 3 of the License,
 * or (at your option) any later version.
 *
 * This source code is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * Please refer to the GNU Public License for more details.
 *
 * You should have received a copy of the GNU Public License along with
 * this source code; if not, write to:
 * Free Software Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 *
 */

#include "script_thread.h"
#include <config.h>
#ifdef WITH_AUDIO
#include <audio_pipewire.h>
#endif
#include <inttypes.h>
#include <string.h>
#include <unistd.h>
#include <sys/time.h>
#include <context.h>
#include <exception>
#include <memory>
#include <mutex>
#include <blitter.h>
#include <controller.h>


#include <jsparser.h>
#include <video_encoder.h>
#include <audio_collector.h>
#include <fps.h>

#include <signal.h>
#include <errno.h>

#include <jutils.h>
#include <fastmemcpy.h>
#include <exceptions.h>

#ifdef WITH_JAVASCRIPT
#include <jsparser_data.h>
#endif

#include <impl_layers.h>
#include <impl_video_encoders.h>
#include <factory.h>

#include "engine/frame_step.h"
#include "engine/frame_storage.h"
#include "media/movie_registration.h"
#ifdef FREEJ_WITH_BLENDER
#include <blender_layer.h>
#endif
#ifdef WITH_PDF
#include <pdf_layer.h>
#endif
#ifdef WITH_LUNASVG
#include "lunasvg_layer.h"
#endif

void fsigpipe (int Sig);
int got_sigpipe;

bool Context::factory_initialized = false;

static void init_factory() {
    Factory<Controller>::set_default_classtype("KeyboardController", "sdl"); // singleton
    Factory<Controller>::set_default_classtype("MouseController", "sdl"); // singleton
    Factory<Controller>::set_default_classtype("TriggerController", "core"); // singleton
    Factory<Controller>::set_default_classtype("OscController", "core");

    Factory<ViewPort>::set_default_classtype("Screen", "sdl"); // singleton
    
    Factory<Layer>::set_default_classtype("GeometryLayer", "basic");
    freej_media::register_movie_layer();
    Factory<Layer>::set_default_classtype("GeneratorLayer","ff_f0r");
    Factory<Layer>::set_default_classtype("ImageLayer","sdl");
#ifdef FREEJ_WITH_BLENDER
    register_blender_layer();
    Factory<Layer>::set_default_classtype("BlenderLayer","egl");
#endif
#ifdef WITH_PDF
    register_pdf_layer();
    Factory<Layer>::set_default_classtype("PDFLayer", "poppler");
#endif
#ifdef WITH_LUNASVG
    register_lunasvg_layer();
    Factory<Layer>::set_default_classtype("SVGLayer", "lunasvg");
#endif
#ifdef WITH_UNICAP
    Factory<Layer>::set_default_classtype("CamLayer", "unicap");
#endif
#ifdef WITH_OPENCV
    Factory<Layer>::set_default_classtype("CamLayer", "opencv");
#endif
#ifdef WITH_V4L
    Factory<Layer>::set_default_classtype("CamLayer", "v4l2");
#endif

#ifdef WITH_CAIRO
    Factory<Layer>::set_default_classtype("VectorLayer", "cairo");
#endif
#ifdef WITH_TEXTLAYER
    Factory<Layer>::set_default_classtype("TextLayer", "truetype");
#endif    
#ifdef WITH_FREI0R
    Factory<Filter>::set_default_classtype("Frei0rFilter", "core");
#endif
    Factory<FilterInstance>::set_default_classtype("FilterInstance", "core");
}

Context::Context() : initialized(false) {

  //audio           = NULL;

  /* initialize fps counter */
  //  framecount      = 0; 
  clear_all       = false;
  start_running   = true;
  quit            = false;
  pause           = false;
  save_to_file    = false;
  interactive     = true;
  poll_events     = true;
  screen          = NULL;

  fps_speed       = 25;

  js = NULL;
  main_javascript[0] = 0x0;

  layers_description = (char*)
" .  - ImageLayer for still images supported by SDL_image (including SVG)\n"
" .  - GeometryLayer for scripted vectorial primitives\n"
#ifdef WITH_V4L
" .  - Video4Linux devices as of BTTV cards and webcams\n"
" .    you can specify the size  /dev/video0%160x120\n"
#endif
#ifdef WITH_FFMPEG
" .  - MovieLayer for video inputs supported by FFmpeg\n"
#endif
#if defined WITH_TEXTLAYER
" .  - TextLayer for text rendered with freetype2 library\n"
#endif
#ifdef WITH_OPENCV
" .  - OpenCV for camera capture\n"
#endif
"\n";

  screens_description = (char*)
" .  - [ sdl   ] screen - Simple Directmedia Layer\n"
" .  - [ soft  ] screen - internal shared buffer\n"
#ifdef WITH_OPENGL
" .  - [ sdlgl ] screen - SDL 3d opengl\n"
" .  - [ gl    ] screen - 3d opengl surface\n"
#endif
#ifdef WITH_AALIB
" .  - [ aa    ] screen - Ascii (aalib) text output\n"
#endif
"\n";

  if (!factory_initialized) {
    init_factory();
    factory_initialized = true;
  }

  if (!init())
    throw FreejError("Could not initialize the FreeJ engine");

}

Context::~Context() {
  quit = true;
  join_threaded();
  reset();

#ifdef WITH_JAVASCRIPT
  delete js;
#endif

  notice ("cu on %s", PACKAGE_URL);
}


// 
// Factory-related methods
//


//
// End of Factory-related methods
//

bool Context::add_screen(ViewPort *scr) {

  if(!scr->initialized) {
    error("can't add screen %s - not initialized yet",scr->name);
    error("use init( width, height, bits_per_pixel )");
    return false;
  }
  screens.prepend(scr);
  screens.sel(0);
  scr->sel(true);
  screen = screens.begin();
  func("screen %s successfully added", scr->name);
  act("screen %s now on top",screen->name);

  return(true);
}

ViewPort *Context::script_screen(const char *type) {
  if (!type) {
    if (auto *current = screens.selected())
      return current;
    type = Factory<ViewPort>::default_classtype("Screen");
  }
  return type && js ? js->shared_screen(type) : nullptr;
}

bool Context::init() {
  if (initialized)
    return true;

  notice("Initializing the FreeJ engine");
#ifdef FREEJ_NATIVE_PROFILE
  act("Native profile %s selects %s", FREEJ_NATIVE_PROFILE, FREEJ_CAPABILITIES);
#endif

  // a fast benchmark to select the best memcpy to use
  find_best_memcpy ();
  

  fps.init(fps_speed);

#ifdef WITH_JAVASCRIPT
  // create javascript object
  try {
    js = new JsParser(this);
  } catch (const FreejError& failure) {
    error("%s", failure.what());
    return false;
  }
#endif

  // register SIGPIPE signal handler (stream error)
  got_sigpipe = false;
  if (signal (SIGPIPE, fsigpipe) == SIG_ERR) {
    error ("Couldn't install SIGPIPE handler"); 
    //   exit (0); lets not be so drastical...
  }

  // refresh the list of available plugins
  plugger.refresh(this);

  initialized = true;
  return true;
}


void Context::frame_loop() {
  std::exception_ptr failure;
  try {
    while (!quit) cafudda(0.0);
  } catch (...) {
    failure = std::current_exception();
  }
  {
    std::lock_guard lock(worker_mutex_);
    running = false;
    worker_done_.notify_all();
  }
  if (failure) std::rethrow_exception(failure);
}

void Context::start() {
  {
    std::lock_guard lock(worker_mutex_);
    if (running) return;
    quit = false;
    running = true;
  }
  frame_loop();
}

void Context::start_threaded() {
  std::lock_guard lock(worker_mutex_);
  if (running) return;
  if (frame_worker_.joinable()) frame_worker_.join();
  quit = false;
  running = true;
  try {
    frame_worker_ = std::thread([this] {
      try { frame_loop(); }
      catch (const std::exception &failure) { error("Frame worker stopped: %s", failure.what()); }
      catch (...) { error("Frame worker stopped with a native exception"); }
      SDL_CleanupTLS();
    });
  } catch (const std::system_error &failure) {
    running = false;
    error("Could not start frame worker: %s", failure.what());
  }
}

void Context::join_threaded() {
  std::unique_lock lock(worker_mutex_);
  if (!frame_worker_.joinable() || frame_worker_.get_id() == std::this_thread::get_id()) return;
  // A background viewport can be waiting on an SDL main-thread presentation.
  while (running && SDL_WasInit(SDL_INIT_EVENTS) && SDL_IsMainThread()) {
    lock.unlock();
    SDL_PumpEvents();
    lock.lock();
    worker_done_.wait_for(lock, std::chrono::milliseconds(2), [&] { return !running; });
  }
  worker_done_.wait(lock, [&] { return !running; });
  if (frame_worker_.joinable()) frame_worker_.join();
}

void Context::cafudda(double secs) {
  // Reserve the JS owner for this frame. Input, polling and presentation stay
  // on the native caller, including a frame requested from a script callback.
  if (js && !script_thread::servicing_host()) {
    script_thread::on_owner([&] { script_thread::on_host([&] { cafudda(secs); }); });
    return;
  }
  freej_engine::FrameHost host{
    {},
    [](ViewPort &screen) {
      freej_engine::FrameAccess::capture(screen);
      screen.show();
    },
    [] {
      timeval now;
      gettimeofday(&now, NULL);
      return now;
    }
  };
  if (poll_events) {
    event.type = SDL_EVENT_FIRST;
    if (SDL_IsMainThread()) SDL_PumpEvents();
    host.dispatch_input = [this] { handle_controllers(); };
  }
  fps.calc_at(freej_engine::step_frame(*this, host));
#ifdef WITH_AUDIO
  PipeWireClient::ReportPlaybackUnderruns();
#endif
  fps.delay();
}

void Context::handle_controllers() {
  {
    std::lock_guard<BaseLinklist> registry(controllers);
    if (polling_controllers_ || resetting_ || reset_requested_)
      return;
  }

  if (SDL_HasEvent(SDL_EVENT_QUIT)) {
    quit = true;
    return;
  }

  // Reserve Ctrl-F for the active viewport.
  if (SDL_PeepEvents(&event, 1, SDL_PEEKEVENT, SDL_EVENT_KEY_DOWN, SDL_EVENT_KEY_DOWN) == 1 &&
      !event.key.repeat && (event.key.mod & SDL_KMOD_CTRL) && event.key.key == SDLK_F) {
    if (auto *screen = screens.selected())
      screen->fullscreen();
    SDL_PeepEvents(&event, 1, SDL_GETEVENT, SDL_EVENT_KEY_DOWN, SDL_EVENT_KEY_DOWN);
  }

  std::vector<Controller *> frame_controllers;
  {
    std::lock_guard<BaseLinklist> registry(controllers);
    if (polling_controllers_ || resetting_ || reset_requested_)
      return;
    for (auto *ctrl = controllers.begin(); ctrl; ctrl = static_cast<Controller *>(ctrl->next))
      frame_controllers.push_back(ctrl);
    polling_controllers_ = true;
  }

  // Poll may run user code that unlinks any controller. Detached entries
  // stay alive until this traversal has released its snapshot.
  std::exception_ptr failure;
  try {
    for (auto *ctrl : frame_controllers)
      if (can_poll_controller(*ctrl))
        ctrl->poll();
  } catch (...) {
    failure = std::current_exception();
  }

  for (;;) {
    std::vector<Controller *> retired;
    {
      std::lock_guard<BaseLinklist> registry(controllers);
      if (retired_controllers_.empty()) {
        polling_controllers_ = false;
        break;
      }
      retired.swap(retired_controllers_);
    }
    for (auto *ctrl : retired)
      delete ctrl;
  }
  settle_script_changes(true);
  if (failure)
    std::rethrow_exception(failure);

  // flushes all events that are leftover
  while (SDL_PeepEvents(&event, 1, SDL_GETEVENT, SDL_EVENT_FIRST, SDL_EVENT_LAST) > 0)
    if (event.type == SDL_EVENT_QUIT)
      quit = true;
  memset(&event, 0x0, sizeof(SDL_Event));
}

bool Context::can_poll_controller(const Controller &ctrl) {
  std::lock_guard<BaseLinklist> registry(controllers);
  return !quit && !resetting_ && !reset_requested_ &&
         ctrl.active && ctrl.list == &controllers;
}

bool Context::register_controller(Controller *ctrl) {
  if (js && !script_thread::is_owner())
    return script_thread::from_owner([&] { return register_controller(ctrl); });
  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);

  if(!ctrl) {
    error("%s called on a NULL object", __PRETTY_FUNCTION__);
    return false;
  }

  std::lock_guard<BaseLinklist> registry(controllers);
  if (resetting_ || reset_requested_ || ctrl->retiring_)
    return false;

  if(! ctrl->initialized ) {
    func("initialising controller %s (%p)",ctrl->name, ctrl);

    script_thread::on_host([&] { ctrl->init(this); });

  } else if(ctrl->env != this) {

    error("controller is already initialised with another context: %x", ctrl->env);
    return false;

  } else 
    warning("controller was already initialised on this context");

  func("controller %s initialized", ctrl->name);

  ctrl->active = true;

  controllers.append(ctrl);
  
  act("registered %s controller", ctrl->name);
  return true;
}

bool Context::rem_controller(Controller *ctrl) {
  if (js && !script_thread::is_owner())
    return script_thread::from_owner([&] { return rem_controller(ctrl); });
  func("%s",__PRETTY_FUNCTION__);
  if(!ctrl) {
    error("%s called on a NULL object", __PRETTY_FUNCTION__);
    return false;
  }

  bool defer;
  {
    std::lock_guard<BaseLinklist> registry(controllers);
    if (ctrl->retiring_ || (ctrl->initialized && ctrl->env != this) ||
        (ctrl->list && ctrl->list != &controllers))
      return false;
    defer = polling_controllers_;
    if (defer)
      retired_controllers_.push_back(ctrl);
    if (js)
      js->forget_controller(ctrl);
    ctrl->retiring_ = true;
    ctrl->active = false;
    ctrl->rem();
    act("removed controller %s", ctrl->name);
  }
  if (!defer)
    script_thread::on_host([&] { delete ctrl; });
  return true;
}

bool Context::add_encoder(VideoEncoder *enc) {
  func("%s",__PRETTY_FUNCTION__);

  ViewPort *scr;
  scr = screens.selected();
  if(!scr) {
    error("no screen initialized, can't add encoder %s", enc->name);
    return(false);
  }
  return( scr->add_encoder(enc) );
}

bool Context::add_layer(Layer *lay) {
  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);

  warning("use of Context::add_layer is DEPRECATED");
  warning("please use ViewPort::add_layer instead");
  warning("a list of screens (view ports) is available");
  warning("kijk in Context::screens Linklist");

  ViewPort *scr = screens.selected();
  if(!scr) {
    error("no screen initialized, can't add layer %s", lay->name);
    return(false);
  }
  return( scr->add_layer(lay) );
  
}

void Context::rem_layer(Layer *lay) {
  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);
    
  ViewPort *scr = screens.selected();
  if (scr)
    scr->rem_layer(lay);
}


int Context::open_script(char *filename) {
  if(!js) {
    error("can't open script %s: javascript interpreter is not initialized", filename);
    return 0;
  }
  return js->open(filename);
}


int Context::parse_js_cmd(const char *cmd) {
  if(!js) {
    error("javascript interpreter is not initialized");
    error("can't parse script \"%s\"",cmd);
    return 0;
  }
  return js->parse(cmd);
}

void Context::settle_script_changes(bool after_poll) {
  if (js && !script_thread::is_owner())
    return js->with_owner([&] { settle_script_changes(after_poll); });
  bool pending_reset;
  {
    std::lock_guard<BaseLinklist> registry(controllers);
    if (polling_controllers_ || resetting_)
      return;
    pending_reset = reset_requested_ ||
                    (js && js->reset_pending_ && js->evaluation_depth_ == 0);
  }
  if (pending_reset)
    reset_at_boundary(after_poll);
  else if (js && js->evaluation_depth_ == 0)
    js->retire_shows();
}

int Context::reset() {
  return reset_at_boundary(false);
}

int Context::reset_at_boundary(bool after_poll) {
  if (js && !script_thread::is_owner())
    return script_thread::from_owner([&] { return reset_at_boundary(after_poll); });
  func("%s",__PRETTY_FUNCTION__);

  bool evaluating;
  std::vector<Controller *> removed;
  {
    std::lock_guard<BaseLinklist> registry(controllers);
    if (resetting_)
      return 1;
    evaluating = js && js->evaluation_depth_ != 0;
    if (polling_controllers_ || (evaluating && !after_poll)) {
      reset_requested_ = true;
      return 1;
    }
    removed.reserve(controllers.len());
    reset_requested_ = false;
    resetting_ = true;
    for (auto *ctrl = controllers.begin(); ctrl;) {
      auto *next = static_cast<Controller *>(ctrl->next);
      if (ctrl->indestructible) {
        ctrl->reset();
      } else {
        if (js)
          js->forget_controller(ctrl);
        ctrl->retiring_ = true;
        ctrl->active = false;
        ctrl->rem();
        removed.push_back(ctrl);
      }
      ctrl = next;
    }
  }

  notice("FreeJ engine reset");

  for (auto *ctrl : removed)
    script_thread::on_host([&] { delete ctrl; });

  if (evaluating) {
    // A caller of run() may still be on the JS stack. The completed poll
    // can release native receivers now, so the caller can rebind their ports.
    js->reset_pending_ = true;
  } else {
    func("deleting %u screens", screens.len() );
    ViewPort *scr = screens.begin();
    while(scr) {
      script_thread::on_host([&] { scr->reset(); });
      if (scr->indestructible) {
          scr = (ViewPort *)scr->next;
      } else {
          if (js)
              js->forget_screen(scr);
          scr->rem();
          script_thread::on_host([&] { delete scr; });
          scr = screens.begin();
      }
    }
    screen = screens.begin();

    if (js)
      js->reset();
  }
  {
    std::lock_guard<BaseLinklist> registry(controllers);
    resetting_ = false;
  }
  //does anyone care about reset() return value?
  return 1; 
}

bool Context::config_check(const char *filename) {
  char tmp[512];

  if(!js) {
    warning("javascript is not initialized");
    warning("no configuration is loaded");
    return(false);
  }

  snprintf(tmp, 512, "%s/.freej/%s", getenv("HOME"), filename);
  if( filecheck(tmp) ) {
    js->open(tmp);
    return(true);
  }

  snprintf(tmp, 512, "/etc/freej/%s", filename);
  if( filecheck(tmp) ) {
    js->open(tmp);
    return(true);
  }

  snprintf(tmp, 512, "%s/%s", DATADIR, filename);
  if( filecheck(tmp) ) {
    js->open(tmp);
    return(true);
  }

  snprintf(tmp, 512, "/usr/lib/freej/%s", filename);
  if( filecheck(tmp) ) {
    js->open(tmp);
    return(true);
  }

  snprintf(tmp, 512, "/usr/local/lib/freej/%s", filename);
  if( filecheck(tmp) ) {
    js->open(tmp);
    return(true);
  }

  snprintf(tmp, 512, "/opt/video/lib/freej/%s", filename);
  if( filecheck(tmp) ) {
    js->open(tmp);
    return(true);
  }

  return(false);
}
	  
void Context::resize(int w, int h) {
  ViewPort *scr = screens.selected();
  if (!scr || w <= 0 || h <= 0)
    return;
  scr->resize_w = w;
  scr->resize_h = h;
  scr->resizing = true;
  scr->changeres = true;
}

void *Context::coords(int x, int y) {
  ViewPort *scr = screens.selected();
  return( scr->coords(x,y) );
}


void fsigpipe (int Sig) {
  if (!got_sigpipe)
    warning ("SIGPIPE - Problems streaming video :-(");
  got_sigpipe = true;
}


//////// implemented layers


Layer *Context::open(char *file, int w, int h) {
  if (!file || !*file)
    return nullptr;

  const bool device = strncasecmp(file, "/dev/", 5) == 0;
  const bool remote_movie = strncasecmp(file, "http://", 7) == 0 ||
      strncasecmp(file, "https://", 8) == 0 || strncasecmp(file, "ftp://", 6) == 0;
  if (!device && !remote_movie && strncasecmp(file, "layer_", 6) != 0) {
    FILE *input = fopen(file, "rb");
    if (!input) {
      error("can't open %s to create a layer: %s", file, strerror(errno));
      return nullptr;
    }
    fclose(input);
  }

  const auto use_viewport_size = [&] {
    if (!w || !h) {
      if (auto *viewport = screens.selected()) {
        w = viewport->geo.w;
        h = viewport->geo.h;
      }
    }
  };
  const auto open_layer = [&](std::unique_ptr<Layer> layer, int width = 0,
                              int height = 0, int bpp = 0) -> Layer * {
    if (layer && layer->init(width, height, bpp) && layer->open(file))
      return layer.release();
    error("can't create a layer with %s", file);
    return nullptr;
  };
  const auto open_movie = [&]() -> Layer * {
#ifdef WITH_FFMPEG
    return open_layer(std::unique_ptr<Layer>(Factory<Layer>::new_instance("MovieLayer")));
#else
    return nullptr;
#endif
  };

  if (strncasecmp(file, "/dev/video", 10) == 0) {
    use_viewport_size();
    unsigned int width = w, height = h;
    if (char *size = strrchr(file, '%')) {
      *size++ = '\0';
      sscanf(size, "%ux%u", &width, &height);
    }
    return open_layer(std::unique_ptr<Layer>(Factory<Layer>::new_instance("CamLayer")),
                      width, height, 32);
  }
  if (remote_movie || strncasecmp(file, "/dev/ieee1394/", 14) == 0)
    return open_movie();
  if (device) {
    error("unsupported layer device: %s", file);
    return nullptr;
  }

  const char *extension = strrchr(file, '.');
  if (extension && strcasecmp(extension, ".glb") == 0) {
#ifdef FREEJ_WITH_BLENDER
    use_viewport_size();
    return open_layer(std::unique_ptr<Layer>(Factory<Layer>::new_instance("BlenderLayer")),w,h,32);
#else
    error("Blender layer support not compiled");
    return nullptr;
#endif
  }
  if (extension && strcasecmp(extension, ".pdf") == 0) {
#ifdef WITH_PDF
    use_viewport_size();
    return open_layer(std::unique_ptr<Layer>(Factory<Layer>::new_instance("PDFLayer")),
                      w, h, 32);
#else
    error("PDF layer support not compiled");
    return nullptr;
#endif
  }
  if (extension && strcasecmp(extension, ".txt") == 0) {
#ifdef WITH_TEXTLAYER
    return open_layer(std::make_unique<TextLayer>());
#else
    error("TXT layer support not compiled");
    return nullptr;
#endif
  }
  if (strncasecmp(file, "layer_goom", 10) == 0) {
    error("goom layer not supported");
    return nullptr;
  }
#ifdef WITH_OPENCV
  if (strcasecmp(file, "layer_opencv_cam") == 0) {
    auto layer = std::make_unique<OpenCVCamLayer>();
    return layer->init() ? layer.release() : nullptr;
  }
#endif

  // SDL_image can read the first picture of some animations or raw movies.
  // Prefer playback for their explicit suffixes, with still-image fallback.
  const bool prefer_movie = extension && (strcasecmp(extension, ".gif") == 0 ||
      strcasecmp(extension, ".apng") == 0 || strcasecmp(extension, ".avifs") == 0 ||
      strcasecmp(extension, ".mjpeg") == 0 || strcasecmp(extension, ".mjpg") == 0);
  if (prefer_movie) {
    if (auto *layer = open_movie())
      return layer;
  }

  std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> image(IMG_Load(file), SDL_DestroySurface);
  if (image) {
    auto layer = std::make_unique<ImageLayer>();
    if (layer->init() && layer->set_surface(image.get(), file))
      return layer.release();
    error("can't create an image layer with %s", file);
    return nullptr;
  }
  if (!prefer_movie) {
    if (auto *layer = open_movie())
      return layer;
  }

  if (strstr(file, "xscreensaver")) {
#ifdef WITH_XSCREENSAVER
    use_viewport_size();
    return open_layer(std::make_unique<XScreenSaverLayer>(), w, h, 32);
#else
    error("no xscreensaver layer support");
    return nullptr;
#endif
  }
  return nullptr;
}
